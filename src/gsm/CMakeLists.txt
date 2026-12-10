list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake")
include(DomainPlugin)

# Provide a derived class (JobsPluginImpl in the parent repo) with real
# handlers instead of CRUD stubs
set(USE_DERIVED_CLASS ON)
build_domain_plugin(gsm generated)
