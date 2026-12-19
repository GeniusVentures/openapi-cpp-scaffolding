# OpenAPI C++ Scaffolding

C++ backend scaffold for GeniusNetwork projects. Provides a plugin framework, storage engine, OpenAPI code generation, and a Boost.Beast HTTP server with Swagger UI.

## Dual-mode root entry

`CMakeLists.txt` is a dual-mode entry driven by `PROJECT_IS_TOP_LEVEL`:

- **Standalone** (the scaffold is the top-level project): the root calls
  `cmake_minimum_required(VERSION 3.24)` and its own `project()`, then includes
  `cmake/standalone.cmake` for CTest, `project_install()`, C++17/PIC
  definitions, thirdparty discovery, the `find_package` set and tool
  pre-seeding. The default `all` target builds and links, and the scaffold
  tests run.
- **Parent-integrated** (`add_subdirectory(backend/scaffold scaffold)`): the
  scaffold does not run standalone setup. The parent keeps control of
  dependencies, compiler settings and tests, restores its policy baseline
  (the `cmake_policy(PUSH/POP)` snapshot taken before the scaffold's
  `cmake_minimum_required(VERSION 3.24)`, plus `CMP0167 OLD`), and supplies
  the `api-specs/` domain specs. Target definitions are shared between both
  modes.

## Standalone build

Prerequisites:

- CMake >= 3.24 and Ninja
- A C++17 compiler
- Python 3
- `@openapitools/openapi-generator-cli` on `PATH` (or pass
  `-DOPENAPI_GENERATOR_CLI=...`)
- A prebuilt `GeniusVentures/thirdparty` tree: found automatically by walking
  up from the scaffold source root to the nearest ancestor owning a canonical
  `GeniusVentures/thirdparty` clone, or supplied explicitly with
  `-DTHIRDPARTY_DIR=<path>` / `-DTHIRDPARTY_BUILD_DIR=<path>`. Standalone
  never downloads thirdparty archives — a missing tree fails configure with
  an actionable error.

From the scaffold repository root (verified in a clean Debug directory):

```bash
cmake -S . -B build/debug -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/debug
ctest --test-dir build/debug --output-on-failure
```

Standalone code generation covers the scaffold-owned specs under `json/` and
writes into the binary tree (`<build>/generated/<domain>/generated`), leaving
tracked sources untouched. Configure-time pre-generation creates the models,
fixes destructors and produces the plugin wrapper before the source globs
run, so the default `all` target compiles and links in one pass. Override
the output root with `-DBACKEND_GENERATED_ROOT=...` if needed.

## Parent integration

In a parent project (with cmaketemplate and the `build/<Platform>/<BuildType>`
flow):

```bash
# Clone as a submodule into your project
git submodule add git@github.com:GeniusVentures/openapi-cpp-scaffolding.git backend/scaffold

# Copy the parent integration template
cp backend/scaffold/CMakeLists.txt.example CMakeLists.txt

# Add your OpenAPI specs
mkdir -p api-specs
cp your_domain_openapi.json api-specs/
```

Then configure and build through the project's `build/<Platform>` entry.

## CMakeLists.txt.example

`CMakeLists.txt.example` at the repository root shows how a parent project wires up this scaffold. It documents:

- **`add_subdirectory(scaffold)`** — how to include the scaffold in your build
- **`api-specs/`** — where to place project-specific OpenAPI specs, and how cmake copies + installs them next to the server binary
- **`backend/`** — where handwritten implementations (config loaders, storage managers, plugin overrides) live alongside the scaffold
- **`frontend/scaffold/`** — integration point for the `openapi-client-scaffold` submodule

Copy it to your project root as a starting point and adapt the project name and paths.

## Directory Layout

```
backend/scaffold/
├── CMakeLists.txt              # Dual-mode root — standalone bootstrap or add_subdirectory component
├── CMakeLists.txt.example      # Parent project integration template (CMake >= 3.24)
├── cmake/
│   ├── standalone.cmake        # Standalone-only bootstrap (CTest, thirdparty, find_package, tools)
│   ├── msvc_gcc_compat.h       # MSVC force-include shim (standalone copy)
│   ├── platform.cmake          # TARGET_PLATFORM resolution
│   └── DomainPlugin.cmake      # build_domain_plugin() macro
├── json/
│   ├── CMakeLists.txt          # Copies + installs specs next to binary
│   └── identity_openapi.json   # Built-in identity domain spec
├── scripts/
│   ├── generate_plugin.py      # Generates plugin wrapper from OpenAPI spec
│   └── fix_generated_destructors.py
├── src/
│   ├── base/                   # Server binary (genius_ai_server) + Swagger UI
│   ├── singleton/              # PluginManager, CServiceLocator, FNV-1a hashing
│   ├── storage/                # IStorageEngine, RocksDBEngine, KeyBuilder
│   ├── outcome/                # outcome::result error handling
│   ├── identity/               # Auth plugin (JWT, PBKDF2, login/logout/refresh)
│   └── tunnel/                 # Cloudflare Tunnel subprocess manager
└── tests/                      # Scaffold test suite
```
