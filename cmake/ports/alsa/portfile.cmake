# Builds nothing: libremidi finds the system's ALSA, which the packages then
# depend on. It brings the configuration files that the library needs.
set(VCPKG_POLICY_EMPTY_PACKAGE enabled)
