// Copyright (c) Files Community
// Licensed under the MIT License.

//! File-extension predicates used across Files.
//!
//! Port of `FileExtensionHelpers` in
//! `src/Files.Shared/Helpers/FileExtensionHelpers.cs`: the `HasExtension`
//! helper, 31 `Is*` predicates, and the picture/video/audio extension lists
//! the app uses to classify folder contents.
//!
//! Behaviour carried over from the C# source:
//!
//! - Inputs are `Option<&str>` (C# `string?`); blank input never matches.
//! - Matching is case-insensitive: C# `StringComparison.OrdinalIgnoreCase`
//!   against these ASCII lists is equivalent to ASCII case folding.
//! - Paths are parsed with Windows separator semantics (`\` and `/`) on every
//!   host so `files-core` behaves the same everywhere; the C# app only runs
//!   on Windows.
//! - [`has_extension`] refuses paths that are existing directories (Files
//!   issue #17094).
//!
//! ```
//! use files_core::file_extensions::{has_extension, is_pdf_file, is_zip_file};
//!
//! // Matching ignores case, like StringComparison.OrdinalIgnoreCase.
//! assert!(is_pdf_file(Some("report.PDF")));
//! assert!(is_zip_file(Some("backup.7z")));
//! assert!(has_extension(Some(r"C:\setup\run.EXE"), &[".exe"]));
//! ```

// Extension lists, verbatim from the C# helper (the three `pub` ones are the
// C# `PictureExtensions`/`VideoExtensions`/`AudioExtensions` properties).

pub const PICTURE_EXTENSIONS: &[&str] = &[
    ".jpg", ".jpeg", ".png", ".gif", ".bmp", ".tif", ".tiff", ".webp", ".heic", ".heif", ".avif",
    ".jxl", ".raw", ".dng",
];
pub const VIDEO_EXTENSIONS: &[&str] = &[
    ".mp4", ".mkv", ".mov", ".avi", ".wmv", ".webm", ".m4v", ".mpg", ".mpeg", ".3gp",
];
pub const AUDIO_EXTENSIONS: &[&str] = &[
    ".mp3", ".flac", ".wav", ".m4a", ".aac", ".ogg", ".opus", ".wma", ".alac", ".aiff",
];
const SIGNABLE_TYPES: &[&str] = &[
    ".aab",
    ".apk",
    ".application",
    ".appx",
    ".appxbundle",
    ".arx",
    ".cab",
    ".cat",
    ".cbx",
    ".cpl",
    ".crx",
    ".dbx",
    ".deploy",
    ".dll",
    ".doc",
    ".docm",
    ".dot",
    ".dotm",
    ".drx",
    ".ear",
    ".efi",
    ".exe",
    ".jar",
    ".js",
    ".manifest",
    ".mpp",
    ".mpt",
    ".msi",
    ".msix",
    ".msixbundle",
    ".msm",
    ".msp",
    ".nupkg",
    ".ocx",
    ".pot",
    ".potm",
    ".ppa",
    ".ppam",
    ".pps",
    ".ppsm",
    ".ppt",
    ".pptm",
    ".ps1",
    ".psm1",
    ".psi",
    ".pub",
    ".sar",
    ".stl",
    ".sys",
    ".vbs",
    ".vdw",
    ".vdx",
    ".vsd",
    ".vsdm",
    ".vss",
    ".vssm",
    ".vst",
    ".vstm",
    ".vsto",
    ".vsix",
    ".vsx",
    ".vtx",
    ".vxd",
    ".war",
    ".wiz",
    ".wsf",
    ".xap",
    ".xla",
    ".xlam",
    ".xls",
    ".xlsb",
    ".xlsm",
    ".xlt",
    ".xltm",
    ".xlsm",
    ".xsn",
];
const IMAGE_FILE_EXTENSIONS: &[&str] = &[
    ".png", ".bmp", ".jpg", ".jpeg", ".jfif", ".gif", ".tiff", ".tif", ".webp", ".jxr",
];
const ICO_CONVERTIBLE_EXTENSIONS: &[&str] = &[".png", ".bmp", ".jpg", ".jpeg", ".jfif"];
const WALLPAPER_EXTENSIONS: &[&str] = &[
    ".png", ".bmp", ".jpg", ".jpeg", ".jfif", ".gif", ".tiff", ".tif", ".jxr",
];
const AUDIO_FILE_EXTENSIONS: &[&str] = &[
    ".mp3", ".m4a", ".ogg", ".oga", ".wav", ".wma", ".aac", ".adt", ".adts", ".cda", ".flac",
];
const VIDEO_FILE_EXTENSIONS: &[&str] = &[
    ".avi", ".mp4", ".webm", ".ogg", ".mov", ".qt", ".m4v", ".mp4v", ".3g2", ".3gp2", ".3gp",
    ".3gpp", ".mkv",
];
const POWERSHELL_EXTENSIONS: &[&str] = &[".ps1"];
const BATCH_EXTENSIONS: &[&str] = &[".bat"];
const ZIP_FILE_EXTENSIONS: &[&str] = &[
    ".zip",
    ".msix",
    ".appx",
    ".msixbundle",
    ".appxbundle",
    ".7z",
    ".rar",
    ".tar",
    ".mcpack",
    ".mcworld",
    ".mrpack",
    ".jar",
    ".gz",
    ".lzh",
];
const BROWSABLE_ZIP_EXTENSIONS: &[&str] = &[
    ".zip", ".7z", ".rar", ".tar", ".gz", ".lzh", ".mrpack", ".jar",
];
const INF_EXTENSIONS: &[&str] = &[".inf"];
const FONT_EXTENSIONS: &[&str] = &[".fon", ".otf", ".ttc", ".ttf"];
const SHORTCUT_EXTENSIONS: &[&str] = &[".lnk"];
const WEB_LINK_EXTENSIONS: &[&str] = &[".url"];
const SHORTCUT_OR_URL_EXTENSIONS: &[&str] = &[".lnk", ".url"];
const EXECUTABLE_EXE_ONLY_EXTENSIONS: &[&str] = &[".exe"];
const EXECUTABLE_EXTENSIONS: &[&str] = &[".exe", ".bat", ".cmd", ".ahk"];
const AHK_EXTENSIONS: &[&str] = &[".ahk"];
const CMD_EXTENSIONS: &[&str] = &[".cmd"];
const MSI_EXTENSIONS: &[&str] = &[".msi"];
const VHD_EXTENSIONS: &[&str] = &[".vhd", ".vhdx"];
const SCREENSAVER_EXTENSIONS: &[&str] = &[".scr"];
const MEDIA_EXTENSIONS: &[&str] = &[
    ".mp4", ".m4v", ".mp4v", ".3g2", ".3gp2", ".3gp", ".3gpp", ".mpg", ".mp2", ".mpeg", ".mpe",
    ".mpv", ".mkv", ".ogg", ".avi", ".wmv", ".mov", ".qt", ".mp3", ".m4a", ".oga", ".wav", ".wma",
    ".aac", ".flac",
];
const CERTIFICATE_EXTENSIONS: &[&str] = &[".cer", ".crt", ".der", ".pfx"];
const SCRIPT_EXTENSIONS: &[&str] = &[".py", ".ahk", ".bat", ".cmd", ".ps1"];
const SYSTEM_EXTENSIONS: &[&str] = &[".dll", ".exe", ".sys", ".inf"];
const MARKDOWN_EXTENSIONS: &[&str] = &[".md", ".markdown"];
const TEXT_EXTENSIONS: &[&str] = &[".txt"];
const RICH_TEXT_EXTENSIONS: &[&str] = &[".rtf"];
const PDF_EXTENSIONS: &[&str] = &[".pdf"];
const HTML_EXTENSIONS: &[&str] = &[".htm", ".html", ".svg"];
const IMAGE_PREVIEW_EXTENSIONS: &[&str] = &[
    ".png", ".jpg", ".jpeg", ".bmp", ".gif", ".tiff", ".ico", ".webp", ".jxr",
];

/// C# `string.IsNullOrWhiteSpace`.
fn is_blank(value: &str) -> bool {
    value.trim().is_empty()
}

/// Port of .NET `Path.GetExtension` (verified against dotnet/runtime's
/// `System.IO.Path`): the extension starts at the last `.` inside the last
/// path segment; a terminal `.` yields no extension. Windows separator
/// semantics are applied on every host because the C# app runs on Windows.
fn path_extension(path: &str) -> &str {
    let last_separator = path.rfind(['/', '\\']);
    let segment = match last_separator {
        Some(index) => &path[index + 1..],
        None => path,
    };
    match segment.rfind('.') {
        Some(index) if index + 1 < segment.len() => &segment[index..],
        _ => "",
    }
}

/// Case-insensitive substring search, matching C#
/// `string.Contains(value, StringComparison.OrdinalIgnoreCase)` for the ASCII
/// needles used here (ASCII-only folding, see the module docs).
fn contains_ignore_case(haystack: &str, needle: &str) -> bool {
    if needle.is_empty() {
        return true;
    }
    let lower_haystack = haystack.to_ascii_lowercase();
    let lower_needle = needle.to_ascii_lowercase();
    lower_haystack.contains(&lower_needle)
}

/// Check if the file extension matches one of the specified extensions.
///
/// `file_path_to_check` may be a path, a file name, or a bare extension —
/// like C#, the extension is taken with `Path.GetExtension`. Blank input
/// never matches, and paths that are existing directories are skipped so a
/// folder named `archive.zip` is not treated as an archive
/// (https://github.com/files-community/Files/issues/17094).
pub fn has_extension(file_path_to_check: Option<&str>, extensions: &[&str]) -> bool {
    let Some(path) = file_path_to_check else {
        return false;
    };
    if is_blank(path) {
        return false;
    }
    // Don't check folder paths to avoid issues
    // https://github.com/files-community/Files/issues/17094
    if std::path::Path::new(path).is_dir() {
        return false;
    }
    let extension = path_extension(path);
    for &candidate in extensions {
        if extension.eq_ignore_ascii_case(candidate) {
            return true;
        }
    }
    false
}

/// Check if the file extension is an image file.
pub fn is_image_file(file_extension_to_check: Option<&str>) -> bool {
    has_extension(file_extension_to_check, IMAGE_FILE_EXTENSIONS)
}

/// Check if the file extension is an image that can be converted to an ICO file.
pub fn is_convertible_to_ico_file(file_extension_to_check: Option<&str>) -> bool {
    has_extension(file_extension_to_check, ICO_CONVERTIBLE_EXTENSIONS)
}

/// Checks if the file can be set as wallpaper.
pub fn is_compatible_to_set_as_windows_wallpaper(file_extension_to_check: Option<&str>) -> bool {
    has_extension(file_extension_to_check, WALLPAPER_EXTENSIONS)
}

/// Check if the file extension is an audio file.
pub fn is_audio_file(file_extension_to_check: Option<&str>) -> bool {
    has_extension(file_extension_to_check, AUDIO_FILE_EXTENSIONS)
}

/// Check if the file extension is a video file.
pub fn is_video_file(file_extension_to_check: Option<&str>) -> bool {
    has_extension(file_extension_to_check, VIDEO_FILE_EXTENSIONS)
}

/// Check if the file extension is a PowerShell script.
pub fn is_powershell_file(file_extension_to_check: Option<&str>) -> bool {
    has_extension(file_extension_to_check, POWERSHELL_EXTENSIONS)
}

/// Check if the file extension is a Batch file.
pub fn is_batch_file(file_extension_to_check: Option<&str>) -> bool {
    has_extension(file_extension_to_check, BATCH_EXTENSIONS)
}

/// Check if the file extension is a zip file (including MSIX/APPX bundles
/// and other archives Files extracts).
pub fn is_zip_file(file_extension_to_check: Option<&str>) -> bool {
    has_extension(file_extension_to_check, ZIP_FILE_EXTENSIONS)
}

/// Check if the file is an archive Files can browse without extracting.
///
/// Unlike the other predicates this scans the whole path for the pattern
/// (C# `filePath.Contains`), returning the first match in list order through
/// the C# `out ext` parameter — e.g. `backup.tar.gz` yields `Some(".tar")`.
pub fn is_browsable_zip_file(file_path: Option<&str>) -> Option<&'static str> {
    let path = file_path?;
    if is_blank(path) {
        return None;
    }
    BROWSABLE_ZIP_EXTENSIONS
        .iter()
        .copied()
        .find(|&extension| contains_ignore_case(path, extension))
}

/// Check if the file extension is a driver inf file.
pub fn is_inf_file(file_extension_to_check: Option<&str>) -> bool {
    has_extension(file_extension_to_check, INF_EXTENSIONS)
}

/// Check if the file extension is a font file (fon, otf, ttc, ttf).
pub fn is_font_file(file_extension_to_check: Option<&str>) -> bool {
    has_extension(file_extension_to_check, FONT_EXTENSIONS)
}

/// Check if the file path is a shortcut file (`.lnk`).
pub fn is_shortcut_file(file_path_to_check: Option<&str>) -> bool {
    has_extension(file_path_to_check, SHORTCUT_EXTENSIONS)
}

/// Check if the file path is a web link file (`.url`).
pub fn is_web_link_file(file_path_to_check: Option<&str>) -> bool {
    has_extension(file_path_to_check, WEB_LINK_EXTENSIONS)
}

/// Check if the file path is a shortcut or web link file (`.lnk`, `.url`).
pub fn is_shortcut_or_url_file(file_path_to_check: Option<&str>) -> bool {
    has_extension(file_path_to_check, SHORTCUT_OR_URL_EXTENSIONS)
}

/// Check if the file path is an executable file (exe, bat, cmd, ahk).
///
/// With `exe_only` only `.exe` counts, mirroring C#'s `exeOnly` parameter.
pub fn is_executable_file(file_path_to_check: Option<&str>, exe_only: bool) -> bool {
    if exe_only {
        has_extension(file_path_to_check, EXECUTABLE_EXE_ONLY_EXTENSIONS)
    } else {
        has_extension(file_path_to_check, EXECUTABLE_EXTENSIONS)
    }
}

/// Check if the file path is an AutoHotkey file.
pub fn is_ahk_file(file_path_to_check: Option<&str>) -> bool {
    has_extension(file_path_to_check, AHK_EXTENSIONS)
}

/// Check if the file path is a cmd file.
pub fn is_cmd_file(file_path_to_check: Option<&str>) -> bool {
    has_extension(file_path_to_check, CMD_EXTENSIONS)
}

/// Check if the file path is an msi installer file.
pub fn is_msi_file(file_path_to_check: Option<&str>) -> bool {
    has_extension(file_path_to_check, MSI_EXTENSIONS)
}

/// Check if the file extension is a vhd disk file (vhd, vhdx).
pub fn is_vhd_file(file_extension_to_check: Option<&str>) -> bool {
    has_extension(file_extension_to_check, VHD_EXTENSIONS)
}

/// Check if the file extension is a screen saver file (`.scr`).
pub fn is_screen_saver_file(file_extension_to_check: Option<&str>) -> bool {
    has_extension(file_extension_to_check, SCREENSAVER_EXTENSIONS)
}

/// Check if the file path is a media (audio/video) file.
pub fn is_media_file(file_path_to_check: Option<&str>) -> bool {
    has_extension(file_path_to_check, MEDIA_EXTENSIONS)
}

/// Check if the file path is a certificate file (cer, crt, der, pfx).
pub fn is_certificate_file(file_path_to_check: Option<&str>) -> bool {
    has_extension(file_path_to_check, CERTIFICATE_EXTENSIONS)
}

/// Check if the file path is a script file (py, ahk, bat, cmd, ps1).
pub fn is_script_file(file_path_to_check: Option<&str>) -> bool {
    has_extension(file_path_to_check, SCRIPT_EXTENSIONS)
}

/// Check if the file path is a system file (dll, exe, sys, inf).
pub fn is_system_file(file_path_to_check: Option<&str>) -> bool {
    has_extension(file_path_to_check, SYSTEM_EXTENSIONS)
}

/// Check if the file is signable (the C# `_signableTypes` set).
///
/// With `is_extension` the input is matched as-is, so it must already be an
/// extension with a leading `.`; otherwise the extension is taken from the
/// path first (C# `Path.GetExtension`).
pub fn is_signable_file(file_path_to_check: Option<&str>, is_extension: bool) -> bool {
    let Some(path) = file_path_to_check else {
        return false;
    };
    if is_blank(path) {
        return false;
    }
    let candidate = if is_extension {
        path
    } else {
        path_extension(path)
    };
    for &extension in SIGNABLE_TYPES {
        if extension.eq_ignore_ascii_case(candidate) {
            return true;
        }
    }
    false
}

/// Check if the file extension is a markdown file (md, markdown).
pub fn is_markdown_file(file_extension_to_check: Option<&str>) -> bool {
    has_extension(file_extension_to_check, MARKDOWN_EXTENSIONS)
}

/// Check if the file extension is a text file.
pub fn is_text_file(file_extension_to_check: Option<&str>) -> bool {
    has_extension(file_extension_to_check, TEXT_EXTENSIONS)
}

/// Check if the file extension is a rich text file.
pub fn is_rich_text_file(file_extension_to_check: Option<&str>) -> bool {
    has_extension(file_extension_to_check, RICH_TEXT_EXTENSIONS)
}

/// Check if the file extension is a PDF file.
pub fn is_pdf_file(file_extension_to_check: Option<&str>) -> bool {
    has_extension(file_extension_to_check, PDF_EXTENSIONS)
}

/// Check if the file extension is an HTML file (htm, html — and svg, which
/// Files previews as markup).
pub fn is_html_file(file_extension_to_check: Option<&str>) -> bool {
    has_extension(file_extension_to_check, HTML_EXTENSIONS)
}

/// Check if the file extension is supported by the image preview pane.
pub fn is_image_preview_file(file_extension_to_check: Option<&str>) -> bool {
    has_extension(file_extension_to_check, IMAGE_PREVIEW_EXTENSIONS)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn has_extension_matches_paths_names_and_bare_extensions() {
        // C# null, empty, and whitespace input all short-circuit to false.
        assert!(!has_extension(None, &[".txt"]));
        assert!(!has_extension(Some(""), &[".txt"]));
        assert!(!has_extension(Some("   "), &[".txt"]));
        // Path, file name, or bare extension — Path.GetExtension accepts all.
        assert!(has_extension(Some(r"C:\photos\cat.JPG"), &[".jpg"]));
        assert!(has_extension(Some("cat.jpeg"), &[".jpeg"]));
        assert!(has_extension(Some(".jpeg"), &[".jpeg"]));
        assert!(!has_extension(Some("cat.heic"), &[".jpg", ".jpeg"]));
        // OrdinalIgnoreCase, in both directions.
        assert!(has_extension(Some("CAT.JPeG"), &[".jpeg"]));
        assert!(has_extension(Some("cat.jpeg"), &[".JPEg"]));
        // A dot-file is its own extension (.NET GetExtension(".gitignore")).
        assert!(has_extension(Some(".gitignore"), &[".gitignore"]));
        // A terminal period is not an extension.
        assert!(!has_extension(Some("report."), &[".txt"]));
        // The extension comes from the last path segment only: a dot in a
        // folder name is not the file's extension (Windows semantics: both
        // `\` and `/` end the scan).
        assert!(!has_extension(Some(r"folder.v2\report"), &[".v2"]));
        assert!(!has_extension(Some("folder.v2/report"), &[".v2"]));
        assert!(has_extension(Some(r"folder.v2\report.v2"), &[".v2"]));
    }

    #[test]
    fn has_extension_ignores_existing_directories() {
        // Files issue #17094: folder paths must not match their extension.
        let id = std::process::id();
        let base = std::env::temp_dir().join(format!("files-core-ext-{id}"));
        let _ = std::fs::remove_dir_all(&base);
        let dir = base.join("archive.zip");
        let file = base.join("backup.zip");
        std::fs::create_dir_all(&dir).expect("mkdir");
        std::fs::write(&file, b"zip").expect("create temp file");

        let dir_str = dir.to_str().expect("utf-8 temp path");
        let file_str = file.to_str().expect("utf-8 temp path");
        assert!(!has_extension(Some(dir_str), &[".zip"]));
        // A real file with the same extension still matches: only existing
        // directories are skipped.
        assert!(has_extension(Some(file_str), &[".zip"]));

        let _ = std::fs::remove_dir_all(&base);
    }

    #[test]
    fn image_predicate_family() {
        assert!(is_image_file(Some(".png")));
        assert!(is_image_file(Some("photo.JPG")));
        assert!(is_image_file(Some(r"C:\a\b.webp")));
        assert!(is_image_file(Some(".jfif")));
        assert!(!is_image_file(Some(".svg")));
        assert!(!is_image_file(None));

        // The ICO-conversion set is a strict subset of the image set.
        assert!(is_convertible_to_ico_file(Some(".bmp")));
        assert!(is_convertible_to_ico_file(Some(".JFIF")));
        assert!(!is_convertible_to_ico_file(Some(".gif")));

        // Wallpaper accepts gif/tiff but (unlike the preview pane) not webp.
        assert!(is_compatible_to_set_as_windows_wallpaper(Some(".gif")));
        assert!(is_compatible_to_set_as_windows_wallpaper(Some(".tif")));
        assert!(!is_compatible_to_set_as_windows_wallpaper(Some(".webp")));

        // The preview pane accepts .ico and .webp but not .jfif, and lists
        // .tiff without the .tif alias.
        assert!(is_image_preview_file(Some(".ico")));
        assert!(is_image_preview_file(Some(".WEBP")));
        assert!(!is_image_preview_file(Some(".jfif")));
        assert!(!is_image_preview_file(Some(".tif")));
        assert!(is_image_preview_file(Some(".tiff")));
    }

    #[test]
    fn media_predicate_family() {
        assert!(is_audio_file(Some(".mp3")));
        assert!(is_audio_file(Some(".FLAC")));
        assert!(!is_audio_file(Some(".mp4")));
        assert!(!is_audio_file(None));

        // .ogg counts as both audio and video in the C# lists.
        assert!(is_video_file(Some(".mkv")));
        assert!(is_video_file(Some(".ogg")));
        assert!(!is_video_file(Some(".mp3")));

        assert!(is_media_file(Some(".mpeg")));
        assert!(is_media_file(Some("song.M4A")));
        // .mp2 is media-only; .alac is audio-only.
        assert!(is_media_file(Some(".mp2")));
        assert!(!is_media_file(Some(".alac")));
        assert!(!is_media_file(Some(".heic")));
    }

    #[test]
    fn script_predicate_family() {
        assert!(is_powershell_file(Some(".ps1")));
        assert!(is_powershell_file(Some(r"C:\s\deploy.PS1")));
        // .psm1 is signable but is not in the PowerShell list.
        assert!(!is_powershell_file(Some(".psm1")));

        assert!(is_batch_file(Some(".bat")));
        assert!(!is_batch_file(Some(".cmd")));
        assert!(is_ahk_file(Some(".ahk")));
        assert!(is_cmd_file(Some(".cmd")));

        assert!(is_script_file(Some(".py")));
        assert!(is_script_file(Some(".PS1")));
        // .js is signable, not a "script file" for Files.
        assert!(!is_script_file(Some(".js")));
        assert!(!is_script_file(None));
    }

    #[test]
    fn executable_and_system_predicate_family() {
        // Default (exeOnly = false): exe, bat, cmd, ahk.
        assert!(is_executable_file(Some("app.exe"), false));
        assert!(is_executable_file(Some("run.bat"), false));
        assert!(is_executable_file(Some("run.ahk"), false));
        assert!(!is_executable_file(Some("lib.dll"), false));
        // exeOnly = true: only .exe.
        assert!(is_executable_file(Some("app.EXE"), true));
        assert!(!is_executable_file(Some("run.bat"), true));
        assert!(!is_executable_file(None, false));

        assert!(is_system_file(Some(".dll")));
        assert!(is_system_file(Some(".sys")));
        assert!(is_system_file(Some(".inf")));
        assert!(!is_system_file(Some(".txt")));

        assert!(is_inf_file(Some(".INF")));
        assert!(!is_inf_file(Some(".ini")));
    }

    #[test]
    fn archive_predicate_family() {
        assert!(is_zip_file(Some(".zip")));
        assert!(is_zip_file(Some("pack.MCWORLD")));
        assert!(is_zip_file(Some(".7z")));
        assert!(is_zip_file(Some(".appxbundle")));
        // GetExtension takes the last dot: ".tar.gz" is checked as ".gz",
        // which the C# zip list contains.
        assert!(is_zip_file(Some(".tar.gz")));
        assert!(!is_zip_file(Some(".txt")));
        assert!(!is_zip_file(Some("folder")));
    }

    #[test]
    fn browsable_zip_file_returns_first_contained_pattern() {
        // The return value is the matched list pattern (C# `out ext`).
        assert_eq!(is_browsable_zip_file(Some(r"C:\dl\game.zip")), Some(".zip"));
        assert_eq!(is_browsable_zip_file(Some("GAME.RAR")), Some(".rar"));
        // First match in list order wins: .tar is checked before .gz.
        assert_eq!(is_browsable_zip_file(Some("backup.tar.gz")), Some(".tar"));
        // The scan covers the whole path, folder names included — this is
        // Contains, not GetExtension.
        assert_eq!(
            is_browsable_zip_file(Some(r"C:\my.zip\readme.txt")),
            Some(".zip")
        );
        // Blank input and non-matches yield None.
        assert_eq!(is_browsable_zip_file(None), None);
        assert_eq!(is_browsable_zip_file(Some("")), None);
        assert_eq!(is_browsable_zip_file(Some("   ")), None);
        assert_eq!(is_browsable_zip_file(Some("notes.txt")), None);
    }

    #[test]
    fn shortcut_and_link_predicate_family() {
        assert!(is_shortcut_file(Some(r"C:\a\app.LNK")));
        assert!(!is_shortcut_file(Some(".url")));
        assert!(is_web_link_file(Some(".url")));
        assert!(!is_web_link_file(Some(".lnk")));
        assert!(is_shortcut_or_url_file(Some(".lnk")));
        assert!(is_shortcut_or_url_file(Some(".URL")));
        assert!(!is_shortcut_or_url_file(Some(".exe")));
        assert!(!is_shortcut_or_url_file(None));
    }

    #[test]
    fn disk_certificate_font_predicate_family() {
        assert!(is_vhd_file(Some(".vhdx")));
        assert!(is_vhd_file(Some(".VHD")));
        assert!(!is_vhd_file(Some(".vmdk")));

        assert!(is_screen_saver_file(Some(".scr")));
        assert!(!is_screen_saver_file(Some(".exe")));

        assert!(is_certificate_file(Some(".pfx")));
        assert!(is_certificate_file(Some(".CER")));
        // .pem is deliberately absent from the C# list.
        assert!(!is_certificate_file(Some(".pem")));

        // C# remarks: font types are fon, otf, ttc, ttf — not woff.
        assert!(is_font_file(Some(".ttf")));
        assert!(is_font_file(Some(".otf")));
        assert!(!is_font_file(Some(".woff")));
    }

    #[test]
    fn document_predicate_family() {
        assert!(is_markdown_file(Some(".md")));
        assert!(is_markdown_file(Some(".MARKDOWN")));
        assert!(!is_markdown_file(Some(".mdown")));

        assert!(is_text_file(Some(".txt")));
        assert!(!is_text_file(Some(".log")));

        assert!(is_rich_text_file(Some(".rtf")));

        assert!(is_pdf_file(Some("paper.PDF")));
        assert!(!is_pdf_file(Some(".doc")));

        assert!(is_html_file(Some(".htm")));
        // Files treats .svg as markup for the html/preview path.
        assert!(is_html_file(Some(".svg")));
        assert!(!is_html_file(Some(".xhtml")));
        assert!(!is_markdown_file(None));
    }

    #[test]
    fn signable_predicate_family() {
        // Path form: the extension is taken with Path.GetExtension first.
        assert!(is_signable_file(Some(r"C:\bin\app.EXE"), false));
        assert!(is_signable_file(Some("lib.dll"), false));
        assert!(is_signable_file(Some(".exe"), false));
        assert!(!is_signable_file(Some("notes.txt"), false));
        // isExtension = true: the input is matched as-is (dot required).
        assert!(is_signable_file(Some(".MSIX"), true));
        assert!(!is_signable_file(Some("msix"), true));
        assert!(!is_signable_file(Some("app.exe"), true));
        // Blank input fails in both modes.
        assert!(!is_signable_file(None, true));
        assert!(!is_signable_file(Some(" "), true));
        assert!(!is_signable_file(Some(""), false));
        // Set quirks: .psm1 signs, .psd1 does not.
        assert!(is_signable_file(Some(".psm1"), false));
        assert!(!is_signable_file(Some(".psd1"), false));

        // .msi is signable, but IsMsiFile is narrower than the signable set.
        assert!(is_msi_file(Some(".msi")));
        assert!(is_msi_file(Some(r"C:\setup.MSI")));
        assert!(!is_msi_file(Some(".msp")));
    }

    #[test]
    fn extension_list_consts_match_csharp_properties() {
        let picture: &[&str] = &[
            ".jpg", ".jpeg", ".png", ".gif", ".bmp", ".tif", ".tiff", ".webp", ".heic", ".heif",
            ".avif", ".jxl", ".raw", ".dng",
        ];
        let video: &[&str] = &[
            ".mp4", ".mkv", ".mov", ".avi", ".wmv", ".webm", ".m4v", ".mpg", ".mpeg", ".3gp",
        ];
        let audio: &[&str] = &[
            ".mp3", ".flac", ".wav", ".m4a", ".aac", ".ogg", ".opus", ".wma", ".alac", ".aiff",
        ];
        assert_eq!(PICTURE_EXTENSIONS, picture);
        assert_eq!(VIDEO_EXTENSIONS, video);
        assert_eq!(AUDIO_EXTENSIONS, audio);
    }
}
