/*
 * version.h - the app's version, shared by the C code and the resources.
 *
 * Major and minor are set here. The patch number comes from the build:
 * GitHub Actions passes the number of commits on main, and publishes the
 * build as release v<major>.<minor>.<patch>. Local builds use 0.
 */
#ifndef TPS_VERSION_H
#define TPS_VERSION_H

#define TPS_VER_MAJOR 1
#define TPS_VER_MINOR 1
#ifndef TPS_VER_PATCH
#define TPS_VER_PATCH 0
#endif

#define TPS_VER_STR2(x) #x
#define TPS_VER_STR(x) TPS_VER_STR2(x)
#define TPS_VER_STRING TPS_VER_STR(TPS_VER_MAJOR) "." TPS_VER_STR(TPS_VER_MINOR) "." TPS_VER_STR(TPS_VER_PATCH)

#endif /* TPS_VERSION_H */
