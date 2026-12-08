// Copyright (c) Files Community. Licensed under the MIT License.
//
// Focused headless tests for Module 4, slice 3b — mount/volume discovery:
// /proc/self/mountinfo parsing (optional fields, octal escapes, malformed
// lines), classification (block/removable/network/ram/pseudo), bind-mount and
// btrfs-subvolume identity, filtering, statvfs(3) capacity (including per-mount
// error resilience), and a read-only smoke check of the live mountinfo.
// (docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md, acceptance B3/B4.)
//
// No test mounts, unmounts, or writes to a real volume. statvfs is exercised
// on a disposable QTemporaryDir and on the live root mount (read-only query).

#include "../src/fs/mount_discovery.h"

#include <QCoreApplication>
#include <QDir>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QTextStream>

#include <QFile>

#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <algorithm>

namespace {

int g_failures = 0;
int g_skips = 0;

QTextStream &out()
{
    static QTextStream stream(stdout);
    return stream;
}

void check(bool condition, const QString &what)
{
    if (!condition) {
        ++g_failures;
        out() << "FAIL: " << what << '\n';
    }
}

void checkEqual(int actual, int expected, const QString &what)
{
    if (actual != expected) {
        ++g_failures;
        out() << "FAIL: " << what << "\n  expected: " << expected
              << "\n  actual:   " << actual << '\n';
    }
}

void checkEqual(const QString &actual, const QString &expected, const QString &what)
{
    if (actual != expected) {
        ++g_failures;
        out() << "FAIL: " << what << "\n  expected: " << expected
              << "\n  actual:   " << actual << '\n';
    }
}

void skip(const QString &what);

template <typename Enum>
void checkEqual(Enum actual, Enum expected, const QString &what)
{
    if (actual != expected) {
        ++g_failures;
        out() << "FAIL: " << what << "\n  expected enum value: " << int(expected)
              << "\n  actual enum value:   " << int(actual) << '\n';
    }
}

void skip(const QString &what)
{
    ++g_skips;
    out() << "SKIP: " << what << '\n';
}

// Finds the mount whose mountPoint is `path`, or nullptr.
const files::fs::MountInfo *findMount(const files::fs::MountListing &listing, const QString &path)
{
    for (const files::fs::MountInfo &mount : listing.mounts) {
        if (mount.mountPoint == path)
            return &mount;
    }
    return nullptr;
}

bool containsMountPoint(const files::fs::MountListing &listing, const QString &path)
{
    return findMount(listing, path) != nullptr;
}

// A synthetic mountinfo document that covers the shapes the parser must
// accept, exactly as the kernel writes them: variable optional fields before
// the " - " separator, octal-escaped spaces/backslashes in paths, a bind mount,
// a btrfs subvolume, pseudo filesystems, removable media, and network mounts.
const char *kSyntheticMountInfo =
    "20 1 254:0 / / rw,relatime shared:1 - ext4 /dev/root rw,discard\n"
    "21 20 0:5 / /dev rw,nosuid shared:2 - devtmpfs devtmpfs rw,size=1024k\n"
    "22 20 0:19 / /proc rw,nosuid,nodev,noexec - proc proc rw\n"
    "23 20 0:20 / /sys rw shared:6 - sysfs sysfs rw\n"
    "30 23 0:25 / /sys/fs/cgroup rw,nosuid - cgroup2 cgroup2 rw,nsdelegate\n"
    "40 20 8:1 / /home rw,relatime - ext4 /dev/sda1 rw\n"
    "41 40 8:1 / /mnt/root-copy\\040with\\040spaces rw,relatime master:3 - ext4 /dev/sda1 rw\n"
    "55 40 8:1 /srv /mnt/subtree-bind rw,relatime - ext4 /dev/sda1 rw\n"
    "42 20 8:17 / /run/media/user/USB\\040Disk rw,nosuid,nodev,relatime "
    "shared:11 - vfat /dev/sdb1 rw,fmask=0022\n"
    "43 20 0:32 / /run/media/user/Back\\134up rw,relatime - exfat /dev/sdc1 rw\n"
    "44 20 0:33 / /mnt/subvol rw,relatime shared:14 - btrfs /dev/nvme0n1p2 rw,"
    "ssd,space_cache=v2,subvol=/@home\n"
    "45 20 0:34 / /mnt/nfs rw,relatime shared:15 - nfs4 server:/export rw,"
    "vers=4.2\n"
    "46 20 0:35 / /mnt/cifs rw,relatime - cifs //server/share rw,ver=3.1.1\n"
    "47 20 0:36 / /home/user/ssh rw,nosuid,nodev,relatime - fuse.sshfs "
    "user@host:/srv rw,user_id=1000\n"
    "48 20 0:37 / /dev/shm rw,nosuid,nodev shared:17 - tmpfs tmpfs rw,size=2g\n"
    "49 20 0:38 / /run rw,nosuid,nodev shared:18 - tmpfs tmpfs rw,mode=755\n"
    "50 20 0:39 / /var/lib/docker/overlay2 rw,relatime - overlay overlay "
    "rw,lowerdir=/x,upperdir=/y\n"
    "51 20 7:0 / /snap/core/1234 ro,nodev,relatime shared:20 - squashfs "
    "/dev/loop0 ro\n"
    "52 20 0:41 / /boot/efi rw,relatime shared:21 - vfat /dev/nvme0n1p1 "
    "rw,fmask=0077\n"
    "53 20 8:33 / /mnt/disk rw,relatime shared:22 - ext4 /dev/sdd1 rw\n"
    "54 20 8:33 / /mnt/disk-backup rw,relatime shared:23 - ext4 /dev/sdd1 rw\n";

// ---------------------------------------------------------------------------
// Parsing
// ---------------------------------------------------------------------------

void testUnescapeMountInfoField()
{
    using files::fs::unescapeMountInfoField;

    checkEqual(unescapeMountInfoField(QStringLiteral("/mnt/usb\\040stick")),
               QStringLiteral("/mnt/usb stick"), "B3 \\040 decodes to a space");
    checkEqual(unescapeMountInfoField(QStringLiteral("/mnt/tab\\011here")),
               QStringLiteral("/mnt/tab\there"), "B3 \\011 decodes to a tab");
    checkEqual(unescapeMountInfoField(QStringLiteral("/mnt/new\\012line")),
               QStringLiteral("/mnt/new\nline"), "B3 \\012 decodes to a newline");
    checkEqual(unescapeMountInfoField(QStringLiteral("/mnt/back\\134up")),
               QStringLiteral("/mnt/back\\up"), "B3 \\134 decodes to a backslash");
    checkEqual(unescapeMountInfoField(QStringLiteral("/plain/path")),
               QStringLiteral("/plain/path"), "B3 an unescaped path is unchanged");
    checkEqual(unescapeMountInfoField(QStringLiteral("/a\\041b")),
               QStringLiteral("/a!b"), "B3 any octal sequence decodes (\\041 = '!')");
    checkEqual(unescapeMountInfoField(QStringLiteral("/trailing\\")),
               QStringLiteral("/trailing\\"), "B3 a trailing lone backslash is kept");
    checkEqual(unescapeMountInfoField(QStringLiteral("/not\\octal")),
               QStringLiteral("/not\\octal"), "B3 a non-octal escape is kept literally");
    checkEqual(unescapeMountInfoField(QStringLiteral("/a\\08b")),
               QStringLiteral("/a\\08b"), "B3 an out-of-range digit (8) is not decoded");
    checkEqual(unescapeMountInfoField(QStringLiteral("/a\\777b")),
               QStringLiteral("/a\\777b"), "B3 an octal value > 255 (\\777) is kept literally");
    checkEqual(unescapeMountInfoField(QStringLiteral("/mnt/\\303\\244")),
               QString::fromUtf8("/mnt/\xc3\xa4"),
               "B3 multi-byte UTF-8 octal sequence (\\303\\244) decodes as UTF-8");
    checkEqual(unescapeMountInfoField(QString()),
               QString(), "B3 an empty field stays empty");
}

void testParseOneLineAndOptionalFields()
{
    files::fs::MountInfo mount;
    // Three optional fields ("shared", "master", a tagged value), a root that
    // is not "/", and an escaped space in both the mount point and the source.
    const QString line = QStringLiteral(
        "99 40 8:1 /Volumes/My\\040Disk /mnt/a\\040b rw,nosuid,relatime "
        "shared:3 master:2 propagate_from:1 - ext4 /dev/sda1 rw,errors=remount-ro");
    check(files::fs::parseMountInfoLine(line, &mount, 7), "B3 a full line parses");
    checkEqual(mount.mountId, 99, "B3 mount id parsed");
    checkEqual(mount.parentId, 40, "B3 parent id parsed");
    checkEqual(mount.majorMinor, QStringLiteral("8:1"), "B3 major:minor parsed");
    checkEqual(mount.root, QStringLiteral("/Volumes/My Disk"), "B3 root is unescaped");
    checkEqual(mount.mountPoint, QStringLiteral("/mnt/a b"), "B3 mount point is unescaped");
    checkEqual(mount.filesystemType, QStringLiteral("ext4"), "B3 filesystem type parsed");
    checkEqual(mount.mountSource, QStringLiteral("/dev/sda1"), "B3 mount source parsed");
    checkEqual(mount.lineNumber, 7, "B3 line number is kept for diagnostics");
    check(mount.mountOptions.contains(QStringLiteral("rw")), "B3 mount options split on ','");
    check(mount.mountOptions.contains(QStringLiteral("nosuid")), "B3 every mount option is kept");
    check(mount.superOptions.contains(QStringLiteral("errors=remount-ro")),
          "B3 super options split on ','");
    checkEqual(mount.optionalFields.value(QStringLiteral("shared")), QStringLiteral("3"),
               "B3 a tagged optional field keeps its value");
    checkEqual(mount.optionalFields.value(QStringLiteral("master")), QStringLiteral("2"),
               "B3 several optional fields are all parsed");
    checkEqual(mount.optionalFields.value(QStringLiteral("propagate_from")), QStringLiteral("1"),
               "B3 the field order of optional fields does not matter");
    check(mount.optionalFields.contains(QStringLiteral("shared")),
          "B3 optional fields are found before the separator");
    check(!mount.optionalFields.contains(QStringLiteral("relatime")),
          "B3 mount options never leak into the optional fields");
    checkEqual(mount.driveKind, files::fs::DriveKind::Fixed,
               "B3 a real filesystem outside removable locations is Fixed");
    check(mount.isBindMount, "B3 a non-/ root outside btrfs is a bind-mount view");
    check(!mount.readOnly, "B3 rw is not read-only");
}

void testParseNoOptionalFields()
{
    files::fs::MountInfo mount;
    const QString line = QStringLiteral("1 0 0:1 / /proc rw,nosuid - proc proc rw");
    check(files::fs::parseMountInfoLine(line, &mount), "B3 a line with no optional fields parses");
    checkEqual(mount.filesystemType, QStringLiteral("proc"), "B3 filesystem type after ' - '");
    check(mount.optionalFields.isEmpty(), "B3 no optional fields means an empty map");
    checkEqual(mount.driveKind, files::fs::DriveKind::Virtual, "B3 proc is a Virtual mount");
}

void testMalformedLines()
{
    files::fs::MountInfo mount;

    check(!files::fs::parseMountInfoLine(QString(), &mount), "B3 an empty line is rejected");
    check(!files::fs::parseMountInfoLine(QStringLiteral("nonsense"), &mount),
          "B3 a single-word line is rejected");
    check(!files::fs::parseMountInfoLine(QStringLiteral("20 1 254:0 / / rw,relatime"),
                                         &mount),
          "B3 a line with no ' - ' separator is rejected");
    check(!files::fs::parseMountInfoLine(QStringLiteral("x 1 254:0 / / rw - ext4 /dev/a rw"),
                                         &mount),
          "B3 a non-numeric mount id is rejected");
    check(!files::fs::parseMountInfoLine(QStringLiteral("20 y 254:0 / / rw - ext4 /dev/a rw"),
                                         &mount),
          "B3 a non-numeric parent id is rejected");
    check(!files::fs::parseMountInfoLine(QStringLiteral("20 1 254:0 / / rw - ext4"),
                                         &mount),
          "B3 a truncated superblock section is rejected");
    check(!files::fs::parseMountInfoLine(QStringLiteral("20 1 254:0 / relative rw - ext4 /dev/a rw"),
                                         &mount),
          "B3 a relative mount point is rejected");
    // The parser tolerates a doubled space (the kernel never writes one) by
    // skipping empty pieces; the empty filesystem type is what must be
    // rejected, and that is proven with a line that really has no type.
    check(!files::fs::parseMountInfoLine(QStringLiteral("20 1 254:0 / / rw -"), &mount),
          "B3 an empty filesystem type is rejected");
}

void testParseWholeDocument()
{
    const files::fs::MountListing listing = files::fs::parseMountInfo(
        QString::fromLatin1(kSyntheticMountInfo) + QStringLiteral("\n\nbroken line\n"));
    checkEqual(listing.malformedLineCount, 1, "B3 exactly the one broken line is counted");
    // 21 data lines + the deliberately broken one.
    checkEqual(listing.parsedLineCount, 22, "B3 every non-empty line is counted");
    checkEqual(listing.mounts.size(), 21, "B3 the malformed line does not abort the parse");
    check(!listing.failed(), "B3 a malformed line is not a document-level failure");
}

// ---------------------------------------------------------------------------
// Classification and identity
// ---------------------------------------------------------------------------

void testClassification()
{
    const files::fs::MountListing listing = files::fs::discoverMountsFromDocument(
        QString::fromLatin1(kSyntheticMountInfo),
        [] {
            files::fs::MountDiscoveryOptions options;
            options.queryCapacity = false; // no statvfs on synthetic paths
            return options;
        }());
    check(!listing.failed(), "B3 the synthetic document parses");

    const files::fs::MountInfo *root = findMount(listing, QStringLiteral("/"));
    check(root != nullptr, "B3 the root mount survives filtering");
    if (root) {
        checkEqual(root->driveKind, files::fs::DriveKind::Fixed, "B3 root ext4 is Fixed");
        checkEqual(root->displayName(), QStringLiteral("/"), "B3 the root's display name is '/'");
        check(!root->hasCapacity(), "B3 with queryCapacity=false no capacity is claimed");
        check(root->capacity.error == files::fs::MountCapacity::ErrorKind::NotQueried,
              "B3 an unqueried capacity says so instead of reporting zero bytes");
    }

    const files::fs::MountInfo *usb = findMount(listing, QStringLiteral("/run/media/user/USB Disk"));
    check(usb != nullptr, "B3 a removable mount point with an escaped space is found");
    if (usb) {
        checkEqual(usb->driveKind, files::fs::DriveKind::Removable,
                   "B3 /run/media/... vfat is Removable");
        checkEqual(usb->displayName(), QStringLiteral("USB Disk"),
                   "B3 a removable volume's display name falls back to the mount basename");
        check(usb->isRemovable(), "B3 DriveKind::Removable answers isRemovable()");
        check(!usb->isBindMount, "B3 a whole-device mount is not a bind mount");
    }

    const files::fs::MountInfo *exfat = findMount(listing,
                                                 QStringLiteral("/run/media/user/Back\\up"));
    check(exfat != nullptr, "B3 an escaped backslash in the mount point survives the round trip");
    if (exfat)
        checkEqual(exfat->driveKind, files::fs::DriveKind::Removable,
                   "B3 exfat under /run/media is Removable");

    const files::fs::MountInfo *btrfs = findMount(listing, QStringLiteral("/mnt/subvol"));
    check(btrfs != nullptr, "B3 a btrfs subvolume mount is listed");
    if (btrfs) {
        check(btrfs->isSubvolume, "B3 subvol= marks the mount as a btrfs subvolume");
        check(!btrfs->isBindMount, "B3 a btrfs subvolume is not called a bind mount");
        checkEqual(btrfs->driveKind, files::fs::DriveKind::Fixed,
                   "B3 /mnt is a manual mount point, so an internal disk there is Fixed");
    }

    const files::fs::MountInfo *nfs = findMount(listing, QStringLiteral("/mnt/nfs"));
    check(nfs != nullptr, "B3 an nfs4 mount is listed");
    if (nfs) {
        checkEqual(nfs->driveKind, files::fs::DriveKind::Network, "B3 nfs4 is Network");
        checkEqual(nfs->category, files::fs::MountCategory::Network, "B3 nfs4 category is Network");
        check(nfs->isNetwork(), "B3 DriveKind::Network answers isNetwork()");
    }

    const files::fs::MountInfo *cifs = findMount(listing, QStringLiteral("/mnt/cifs"));
    check(cifs != nullptr, "B3 a cifs mount is listed");
    if (cifs)
        checkEqual(cifs->driveKind, files::fs::DriveKind::Network, "B3 cifs is Network");

    const files::fs::MountInfo *sshfs = findMount(listing, QStringLiteral("/home/user/ssh"));
    check(sshfs != nullptr, "B3 a fuse.sshfs mount is listed");
    if (sshfs)
        checkEqual(sshfs->driveKind, files::fs::DriveKind::Network, "B3 fuse.sshfs is Network");

    // Filtered by default: pseudo filesystems, /dev, /sys, /proc, /run, squashfs,
    // /boot/efi and container overlay plumbing.
    check(!containsMountPoint(listing, QStringLiteral("/proc")),
          "B3 /proc is filtered out");
    check(!containsMountPoint(listing, QStringLiteral("/sys")),
          "B3 /sys is filtered out");
    check(!containsMountPoint(listing, QStringLiteral("/dev")),
          "B3 /dev is filtered out");
    check(!containsMountPoint(listing, QStringLiteral("/sys/fs/cgroup")),
          "B3 /sys/fs/cgroup is filtered out");
    check(!containsMountPoint(listing, QStringLiteral("/run")),
          "B3 /run (ramdisk system path) is filtered out");
    check(!containsMountPoint(listing, QStringLiteral("/snap/core/1234")),
          "B3 a snap squashfs loop is filtered out");
    check(!containsMountPoint(listing, QStringLiteral("/var/lib/docker/overlay2")),
          "B3 container overlay plumbing is filtered out");
    check(!containsMountPoint(listing, QStringLiteral("/boot/efi")),
          "B3 the EFI system partition is filtered out");

    // /dev/shm is user-facing RAM storage and is kept as a ramdisk.
    const files::fs::MountInfo *shm = findMount(listing, QStringLiteral("/dev/shm"));
    check(shm != nullptr, "B3 /dev/shm is kept as RAM storage");
    if (shm) {
        checkEqual(shm->driveKind, files::fs::DriveKind::RamDisk, "B3 /dev/shm is RamDisk");
        checkEqual(shm->category, files::fs::MountCategory::Memory,
                   "B3 /dev/shm category is Memory");
        check(shm->isRamDisk(), "B3 DriveKind::RamDisk answers isRamDisk()");
    }

    // A *duplicate* bind mount (same device, same root) collapses into the
    // first row; a *subtree* bind (same device, different root) is a different
    // path and stays. Both rules are documented in the slice doc.
    check(!containsMountPoint(listing, QStringLiteral("/mnt/root-copy with spaces")),
          "B3 a duplicate bind-mount view with an escaped space is collapsed");
    check(containsMountPoint(listing, QStringLiteral("/home")),
          "B3 the first mount of a device survives deduplication");
    check(containsMountPoint(listing, QStringLiteral("/mnt/subtree-bind")),
          "B3 a subtree bind (same device, different root) stays a separate row");
    check(containsMountPoint(listing, QStringLiteral("/mnt/disk")),
          "B3 /mnt/disk (device /dev/sdd1) is kept");
    check(!containsMountPoint(listing, QStringLiteral("/mnt/disk-backup")),
          "B3 a second view of /dev/sdd1 at root / is deduplicated");
}

void testPseudoTablesAreExplicit()
{
    for (const char *type : {"proc", "sysfs", "devtmpfs", "devpts", "cgroup", "cgroup2",
                             "pstore", "bpf", "tracefs", "debugfs", "securityfs",
                             "configfs", "fusectl", "mqueue", "hugetlbfs", "autofs",
                             "nsfs", "rpc_pipefs"}) {
        check(files::fs::isPseudoFilesystemType(QString::fromLatin1(type)),
              QStringLiteral("B3 %1 is a pseudo filesystem").arg(QString::fromLatin1(type)));
    }
    for (const char *type : {"ext4", "btrfs", "xfs", "vfat", "exfat", "ntfs3", "zfs",
                             "nfs", "nfs4", "cifs", "smb3", "tmpfs", "fuse.sshfs"}) {
        check(!files::fs::isPseudoFilesystemType(QString::fromLatin1(type)),
              QStringLiteral("B3 %1 is not a pseudo filesystem").arg(QString::fromLatin1(type)));
    }

    check(files::fs::isPseudoMountPoint(QStringLiteral("/proc/sys")),
          "B3 /proc/sys is a pseudo mount point");
    check(files::fs::isPseudoMountPoint(QStringLiteral("/sys/kernel")),
          "B3 /sys/kernel is a pseudo mount point");
    check(files::fs::isPseudoMountPoint(QStringLiteral("/run/lock")),
          "B3 /run/lock is a pseudo mount point");
    check(!files::fs::isPseudoMountPoint(QStringLiteral("/run/media/user/usb")),
          "B3 /run/media is a removable location, not a pseudo path");
    check(!files::fs::isPseudoMountPoint(QStringLiteral("/home/user")),
          "B3 a home directory is not a pseudo path");
    check(!files::fs::isPseudoMountPoint(QStringLiteral("/mnt/data")),
          "B3 /mnt is not a pseudo path");
    check(!files::fs::isPseudoMountPoint(QStringLiteral("/")),
          "B3 the root is never hidden");
    check(files::fs::isPseudoMountPoint(QStringLiteral("/etc/hosts")),
          "B3 a file bind mount under /etc is not a drive");
    check(!files::fs::isPseudoMountPoint(QStringLiteral("/etc/hosts-backup")),
          "B3 the /etc/hosts rule is component-boundary exact");
}

void testIncludePseudoOption()
{
    files::fs::MountDiscoveryOptions options;
    options.queryCapacity = false;
    options.includePseudoFilesystems = true;
    const files::fs::MountListing listing = files::fs::discoverMountsFromDocument(
        QString::fromLatin1(kSyntheticMountInfo), options);

    check(listing.mounts.size() > 0, "B3 includePseudoFilesystems returns mounts");
    check(containsMountPoint(listing, QStringLiteral("/proc")),
          "B3 includePseudoFilesystems keeps /proc");
    check(containsMountPoint(listing, QStringLiteral("/sys")),
          "B3 includePseudoFilesystems keeps /sys");
    check(containsMountPoint(listing, QStringLiteral("/run")),
          "B3 includePseudoFilesystems keeps system tmpfs mounts");
    check(containsMountPoint(listing, QStringLiteral("/snap/core/1234")),
          "B3 includePseudoFilesystems keeps snap squashfs loops");

    // Network filtering is independent.
    files::fs::MountDiscoveryOptions noNetwork;
    noNetwork.queryCapacity = false;
    noNetwork.includeNetwork = false;
    const files::fs::MountListing filtered = files::fs::discoverMountsFromDocument(
        QString::fromLatin1(kSyntheticMountInfo), noNetwork);
    check(!containsMountPoint(filtered, QStringLiteral("/mnt/nfs")),
          "B3 includeNetwork=false removes nfs mounts");
    check(!containsMountPoint(filtered, QStringLiteral("/mnt/cifs")),
          "B3 includeNetwork=false removes cifs mounts");
    check(containsMountPoint(filtered, QStringLiteral("/home")),
          "B3 includeNetwork=false keeps local mounts");

    // Deduplication can be turned off.
    files::fs::MountDiscoveryOptions noDedup;
    noDedup.queryCapacity = false;
    noDedup.deduplicateBindMounts = false;
    const files::fs::MountListing all = files::fs::discoverMountsFromDocument(
        QString::fromLatin1(kSyntheticMountInfo), noDedup);
    check(containsMountPoint(all, QStringLiteral("/mnt/root-copy with spaces")),
          "B3 deduplicateBindMounts=false keeps duplicate bind views");
    check(containsMountPoint(all, QStringLiteral("/mnt/disk-backup")),
          "B3 deduplicateBindMounts=false keeps the second /dev/sdd1 view");
}

void testVolumeIdentityStable()
{
    // Same device + same root -> same identity, whatever the mount point.
    const QString doc = QStringLiteral(
        "10 1 8:1 / /a rw - ext4 /dev/sda1 rw\n"
        "11 1 8:1 / /b rw - ext4 /dev/sda1 rw\n"
        "12 1 8:1 /sub /c rw - btrfs /dev/sda1 rw,subvol=/sub\n");
    files::fs::MountDiscoveryOptions options;
    options.queryCapacity = false;
    options.deduplicateBindMounts = false;
    const files::fs::MountListing listing = files::fs::discoverMountsFromDocument(doc, options);
    checkEqual(listing.mounts.size(), 3, "B3 three synthetic mounts parsed");
    if (listing.mounts.size() == 3) {
        checkEqual(listing.mounts[0].volumeId(), listing.mounts[1].volumeId(),
                   "B3 bind views of one device share a volume id (DrivesViewModel merge key)");
        check(listing.mounts[0].volumeId() != listing.mounts[2].volumeId(),
              "B3 a btrfs subvolume has a different volume id from the whole device");

        // A dedicated dedupe pass collapses the bind view but keeps the
        // subvolume.
        options.deduplicateBindMounts = true;
        const files::fs::MountListing deduped = files::fs::discoverMountsFromDocument(doc, options);
        checkEqual(deduped.mounts.size(), 2, "B3 dedupe collapses the bind view only");
    }
}

// ---------------------------------------------------------------------------
// statvfs
// ---------------------------------------------------------------------------

void testStatvfsOnTemporaryDirectory()
{
    QTemporaryDir dir;
    if (!dir.isValid()) {
        ++g_failures;
        out() << "FAIL: QTemporaryDir invalid\n";
        return;
    }

    const files::fs::MountCapacity capacity = files::fs::queryMountCapacity(dir.path());
    check(capacity.ok(), "B3 statvfs succeeds on a real temporary directory");
    check(capacity.totalBytes > 0, "B3 statvfs reports a non-zero total size");
    check(capacity.blockSize > 0, "B3 statvfs reports a block size");
    check(capacity.availableBytes <= capacity.totalBytes,
          "B3 available bytes never exceed total bytes");
    check(capacity.freeBytes <= capacity.totalBytes, "B3 free bytes never exceed total bytes");
    check(capacity.usedBytes() <= capacity.totalBytes, "B3 used bytes never exceed total");
    check(capacity.usedFraction() >= 0.0 && capacity.usedFraction() <= 1.0,
          "B3 used fraction stays in [0, 1]");
    check(capacity.hasCapacity(), "B3 a real filesystem reports capacity (ShowDriveDetails)");
    check(capacity.error == files::fs::MountCapacity::ErrorKind::None,
          "B3 a successful statvfs carries no error");

    // Cross-check against the raw call, so the wrapper is not inventing values.
    struct statvfs raw;
    if (::statvfs(QFile::encodeName(dir.path()).constData(), &raw) == 0) {
        const quint64 fragment = raw.f_frsize != 0 ? raw.f_frsize : raw.f_bsize;
        check(capacity.totalBytes == static_cast<quint64>(raw.f_blocks) * fragment,
              "B3 total bytes match statvfs f_blocks * f_frsize");
        check(capacity.availableBytes == static_cast<quint64>(raw.f_bavail) * fragment,
              "B3 available bytes match statvfs f_bavail * f_frsize");
        check(capacity.readOnly == ((raw.f_flag & ST_RDONLY) != 0),
              "B3 read-only flag matches ST_RDONLY");
    }
}

void testStatvfsErrors()
{
    // A missing path -> NotFound, never an exception or a zeroed success.
    const files::fs::MountCapacity missing =
        files::fs::queryMountCapacity(QStringLiteral("/nonexistent/mount/point/xyz"));
    check(!missing.ok(), "B3 statvfs on a missing path fails");
    check(missing.error == files::fs::MountCapacity::ErrorKind::NotFound,
          "B3 a missing mount point maps to ErrorKind::NotFound");
    check(!missing.hasCapacity(), "B3 a failed statvfs never claims capacity");
    checkEqual(missing.totalBytes, quint64(0), "B3 a failed statvfs reports no fabricated total");

    check(files::fs::queryMountCapacity(QString()).error
              == files::fs::MountCapacity::ErrorKind::NotFound,
          "B3 an empty mount point maps to NotFound");

    // statvfs(2) resolves the path, so it needs search (x) permission on every
    // *parent* component; it needs nothing from the final component itself. To
    // provoke EACCES the lock must therefore be on an ancestor.
    if (::geteuid() == 0) {
        skip("B3 unsearchable mount point needs a non-root user");
    } else {
        QTemporaryDir root;
        const QString blocked = QDir(root.path()).filePath(QStringLiteral("blocked"));
        const QString inside = QDir(blocked).filePath(QStringLiteral("mount"));
        check(QDir().mkpath(inside), "B3 unsearchable fixture directory created");
        check(::chmod(QFile::encodeName(blocked).constData(), 0000) == 0,
              "B3 ancestor mode changed to 0000");
        const files::fs::MountCapacity denied = files::fs::queryMountCapacity(inside);
        check(denied.error == files::fs::MountCapacity::ErrorKind::PermissionDenied,
              "B3 a mount point under an unsearchable ancestor maps to PermissionDenied");
        check(denied.errnoValue == EACCES, "B3 the denied capacity keeps errno EACCES");
        ::chmod(QFile::encodeName(blocked).constData(), 0700);
    }
}

void testPerMountErrorResilience()
{
    // A document mixing a real mount point (the QTemporaryDir) with ones that
    // do not exist: the failures must be reported per mount and must not stop
    // the scan.
    QTemporaryDir realMount;
    if (!realMount.isValid()) {
        ++g_failures;
        out() << "FAIL: QTemporaryDir invalid\n";
        return;
    }
    const QString document = QStringLiteral(
        "60 1 254:9 / %1 rw - ext4 /dev/loop9 rw\n"
        "61 1 8:1 / /nonexistent/one rw - ext4 /dev/sda1 rw\n"
        "62 1 8:2 / /nonexistent/two rw - ext4 /dev/sdb1 rw\n")
        .arg(realMount.path());

    files::fs::MountDiscoveryOptions options;
    options.queryCapacity = true;
    const files::fs::MountListing listing =
        files::fs::discoverMountsFromDocument(document, options);

    checkEqual(listing.mounts.size(), 3, "B3 every mount is kept when statvfs fails");
    const files::fs::MountInfo *good = findMount(listing, realMount.path());
    check(good && good->capacity.ok(), "B3 the reachable mount reports capacity");
    const files::fs::MountInfo *bad = findMount(listing, QStringLiteral("/nonexistent/one"));
    check(bad && bad->capacity.error == files::fs::MountCapacity::ErrorKind::NotFound,
          "B3 an unreachable mount reports its own NotFound");
    const files::fs::MountInfo *bad2 = findMount(listing, QStringLiteral("/nonexistent/two"));
    check(bad2 && bad2->capacity.error == files::fs::MountCapacity::ErrorKind::NotFound,
          "B3 a second unreachable mount is reported too (the scan continued)");

    // hideUnreadableCapacity is the opt-in strict variant.
    files::fs::MountDiscoveryOptions strict = options;
    strict.hideUnreadableCapacity = true;
    const files::fs::MountListing filtered =
        files::fs::discoverMountsFromDocument(document, strict);
    checkEqual(filtered.mounts.size(), 1,
               "B3 hideUnreadableCapacity removes only the unreadable mounts");
    check(findMount(filtered, realMount.path()) != nullptr,
          "B3 hideUnreadableCapacity keeps the readable mount");
}

void testOverlayAndUnknownFilesystems()
{
    // overlay: container root plumbing unless it is mounted at "/", where it is
    // the container's root disk.
    const QString doc = QStringLiteral(
        "70 1 0:70 / / rw - overlay overlay rw,lowerdir=/a,upperdir=/b\n"
        "71 1 0:71 / /var/lib/docker/overlay2/x rw - overlay overlay rw\n"
        "72 1 0:72 / /run/foo rw - fuse.unknownmagic magic rw,user_id=0\n"
        "73 1 8:81 / /media/user/disk rw - ext4 /dev/sdz1 rw\n"
        "74 1 8:82 / /run/media/user/label rw - fuseblk /dev/sdy1 rw\n");
    files::fs::MountDiscoveryOptions options;
    options.queryCapacity = false;
    const files::fs::MountListing listing =
        files::fs::discoverMountsFromDocument(doc, options);

    const files::fs::MountInfo *root = findMount(listing, QStringLiteral("/"));
    check(root != nullptr, "B3 an overlay on / is kept");
    if (root) {
        checkEqual(root->driveKind, files::fs::DriveKind::Fixed,
                   "B3 an overlay on / is the container's Fixed root");
    }
    check(!containsMountPoint(listing, QStringLiteral("/var/lib/docker/overlay2/x")),
          "B3 container overlay plumbing is filtered");
    check(!containsMountPoint(listing, QStringLiteral("/run/foo")),
          "B3 an unknown fuse mount under /run is filtered as system plumbing");

    const files::fs::MountInfo *removable = findMount(listing, QStringLiteral("/media/user/disk"));
    check(removable != nullptr, "B3 a /media mount is kept");
    if (removable)
        checkEqual(removable->driveKind, files::fs::DriveKind::Removable,
                   "B3 /media is a removable-media location");

    // fuseblk is a real (NTFS-3G) block filesystem, not a pseudo one; the
    // positive table does not name it, so it falls through to the FUSE rule and
    // is shown rather than hidden (hiding a mount looks like data loss).
    const files::fs::MountInfo *fuseblk = findMount(listing, QStringLiteral("/run/media/user/label"));
    check(fuseblk != nullptr, "B3 a fuseblk mount is kept");
    if (fuseblk) {
        checkEqual(fuseblk->driveKind, files::fs::DriveKind::Removable,
                   "B3 an unnamed FUSE block filesystem is Removable, never hidden");
        check(fuseblk->isRemovable(), "B3 fuseblk answers isRemovable()");
    }
}

void testAccessorsAndHelpers()
{
    files::fs::MountInfo mount;
    mount.mountPoint = QStringLiteral("/mnt/Data");
    mount.filesystemType = QStringLiteral("ext4");
    checkEqual(mount.displayName(), QStringLiteral("Data"),
               "B3 a label-less volume falls back to the mount basename");

    mount.volumeLabel = QStringLiteral("My Disk");
    checkEqual(mount.displayName(), QStringLiteral("My Disk"),
               "B3 a volume label wins over the mount basename");

    mount.mountPoint = QStringLiteral("/");
    mount.volumeLabel.clear();
    checkEqual(mount.displayName(), QStringLiteral("/"),
               "B3 the root's display name is '/' and never empty");

    files::fs::MountCapacity capacity;
    capacity.totalBytes = 1000;
    capacity.freeBytes = 400;
    capacity.availableBytes = 300;
    checkEqual(qint64(capacity.usedBytes()), qint64(600), "B3 used bytes = total - free");
    check(capacity.usedFraction() > 0.599 && capacity.usedFraction() < 0.601,
          "B3 used fraction matches used / total");
    check(capacity.hasCapacity(), "B3 a successful query has capacity");
    capacity.error = files::fs::MountCapacity::ErrorKind::Stale;
    check(!capacity.hasCapacity(), "B3 an errored capacity never reports capacity");

    files::fs::MountCapacity empty;
    checkEqual(qint64(empty.usedBytes()), qint64(0), "B3 an empty capacity has no used bytes");
    check(empty.usedFraction() == 0.0, "B3 an empty capacity has a zero fraction");

    // DriveItem's PercentageUsed equivalent on a read-only live mount is
    // exercised by the smoke test; here the flags round-trip.
    files::fs::MountCapacity flags;
    flags.readOnly = true;
    check(flags.readOnly, "B3 read-only survives on MountCapacity");
}

// ---------------------------------------------------------------------------
// Live smoke check (read-only)
// ---------------------------------------------------------------------------

void testLiveMountInfoSmoke()
{
    const files::fs::MountListing listing = files::fs::discoverMounts(
        [] {
            files::fs::MountDiscoveryOptions options;
            options.queryCapacity = true;
            return options;
        }());
    check(!listing.failed(), "B3 live /proc/self/mountinfo is readable");
    if (listing.failed()) {
        out() << "  cause: " << listing.cause.message << '\n';
        return;
    }
    check(listing.parsedLineCount > 0, "B3 live mountinfo has at least one line");
    checkEqual(listing.malformedLineCount, 0, "B3 every live mountinfo line parses");
    check(listing.mounts.size() > 0, "B3 live discovery returns at least the root mount");

    // " - " appears in every live line and optional fields vary: the parser
    // must not depend on their count.
    const files::fs::MountListing unfiltered = files::fs::discoverMounts(
        [] {
            files::fs::MountDiscoveryOptions options;
            options.includePseudoFilesystems = true;
            options.queryCapacity = false;
            return options;
        }());
    check(unfiltered.mounts.size() >= listing.mounts.size(),
          "B3 including pseudo filesystems never returns fewer mounts");
    bool sawRoot = false;
    for (const files::fs::MountInfo &mount : unfiltered.mounts) {
        if (mount.mountPoint == QStringLiteral("/"))
            sawRoot = true;
    }
    check(sawRoot, "B3 the live table contains the root mount even unfiltered");

    // Read-only sanity: a live mount's capacity query never throws and a
    // mount whose point does not exist is an error, not a crash. (No volume is
    // mounted, unmounted, or written.)
    for (const files::fs::MountInfo &mount : listing.mounts) {
        check(mount.mountPoint.startsWith(QLatin1Char('/')),
              "B3 every live mount point is absolute");
        check(!mount.filesystemType.isEmpty(), "B3 every live mount has a filesystem type");
        check(!mount.majorMinor.isEmpty(), "B3 every live mount has major:minor");
        if (mount.capacity.error != files::fs::MountCapacity::ErrorKind::None) {
            out() << "  note: statvfs failed for " << mount.mountPoint << ": "
                  << mount.capacity.message << '\n';
        }
    }
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);

    testUnescapeMountInfoField();
    testParseOneLineAndOptionalFields();
    testParseNoOptionalFields();
    testMalformedLines();
    testParseWholeDocument();
    testClassification();
    testPseudoTablesAreExplicit();
    testIncludePseudoOption();
    testVolumeIdentityStable();
    testStatvfsOnTemporaryDirectory();
    testStatvfsErrors();
    testPerMountErrorResilience();
    testOverlayAndUnknownFilesystems();
    testAccessorsAndHelpers();
    testLiveMountInfoSmoke();

    if (g_failures == 0) {
        out() << "PASS: mount discovery (mountinfo parsing, classification, "
                 "filter, statvfs)"
              << (g_skips > 0 ? QStringLiteral(" with %1 skip(s)").arg(g_skips) : QString())
              << '\n';
        out().flush();
        return 0;
    }
    out() << g_failures << " failure(s)\n";
    out().flush();
    return 1;
}
