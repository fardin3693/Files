// Copyright (c) Files Community. Licensed under the MIT License.
//
// Static Qt resolves platform plugins at build time, so a statically linked
// test executable must reference the offscreen plugin explicitly (the recipe
// in docs/OMARCHY-NAME-SORT-SLICE.md). Shared Qt loads the plugin from the
// plugin directory at runtime and this translation unit stays empty.

#include <QtPlugin>

#if defined(FILES_STATIC_QT_OFFSCREEN)
Q_IMPORT_PLUGIN(QOffscreenIntegrationPlugin)
#endif
