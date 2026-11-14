#include "core/build_info.h"

#include "core/bs_build_info.h" /* BS_BUILD_COMMIT, BS_BUILD_DATE (generated) */

/* BS_VERSION and BS_BUILD_TYPE come from src/core/meson.build. */
const char *bs_build_line(void)
{
    return "bigscreen " BS_VERSION " (commit " BS_BUILD_COMMIT ", built " BS_BUILD_DATE ", " BS_BUILD_TYPE ")";
}
