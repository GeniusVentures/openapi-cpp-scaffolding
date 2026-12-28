/**
 * @file       main.cpp
 * @brief      Server entry point — HTTP server with plugin loading and lifecycle
 * @date       2026-05-25
 * @author     Kenneth L. Hurley
 */

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>

#include <boost/asio.hpp>
#include <boost/beast.hpp>

#include <openssl/rand.h>

#include "Platform.hpp"
#include "singleton/PluginManager.hpp"
#include "singleton/CServiceLocator.hpp"
#include "singleton/fnv1a.hpp"
#include "storage/RocksDBEngine.hpp"
#include "storage/KeyBuilder.hpp"
#include "base/http_status_for_result.hpp"
#include "base/DeploymentMode.hpp"
#include "nlohmann/json.hpp"
#include "identity/auth_utils.hpp"
#include "logging.hpp"

namespace net       = boost::asio;
namespace beast     = boost::beast;
namespace http      = beast::http;
using tcp           = net::ip::tcp;

namespace
{

/// PluginManager pointer — set in main(), used by HttpSession for routing.
PluginManager* g_pluginManager = nullptr;

/// Executable directory — all assets live next to the binary (cmake copies them there).
std::string g_exeDir;

/// JWT signing secret — loaded from environment or config file.
std::string g_jwtSecret;

/// Storage engine — registered in the service locator at startup and held
/// here for the per-request session/permission check (the JwtSecret global
/// pattern: the request path resolves services through file-scope globals
/// rather than threading state through HttpSession). Null at request time
/// fails closed (D-05 item 4).
IStorageEngine* g_storageEngine = nullptr;

/// Deployment mode (D-03) — loaded from GENIUS_DEPLOYMENT_MODE; Production is
/// the fail-safe default. Registered in the service locator so plugins
/// (identity seed gating) consume it exactly like JwtSecret.
DeploymentMode g_deploymentMode = DeploymentMode::Production;

/// Production administrator bootstrap email (P-05) — consumed from
/// GENIUS_ADMIN_EMAIL once at startup, delivered to the identity plugin
/// through the locator, then cleared from the environment. Empty when the
/// variable was not set.
std::string g_adminBootstrapEmail;

/// Production administrator bootstrap password (P-05) — consumed from
/// GENIUS_ADMIN_PASSWORD once at startup, delivered to the identity plugin
/// through the locator, then cleared from the environment. Never logged.
std::string g_adminBootstrapPassword;

// ============================================================================
// JWT secret constants (A-10/WR-12, P-08/B-H)
// ============================================================================

/// Minimum JWT signing-secret length in characters — 256 bits of material.
/// Pre-existing configured keys of at least this length are accepted as-is
/// (B-H: the 64-hex shape is the generator's own format, never a demand on
/// operator configuration).
constexpr size_t kJwtSecretMinChars = 32;

/// CSPRNG material length for the generated fallback secret (RAND_bytes).
constexpr size_t kJwtSecretByteLength = 32;

/// Hex rendering of kJwtSecretByteLength bytes — the generated secret's shape.
constexpr size_t kJwtSecretHexChars = 64;

///
/// Verify the JWT secret file is USER-ONLY (P-08/B-H post-publication
/// verification): a signing secret readable by any other local account can
/// mint tokens for every tenant, so a violation fails closed — the server
/// never runs with it. The check delegates to the platform abstraction
/// (os/GENIUS_PLATFORM/Platform.hpp IsFileUserOnly): POSIX reads the real
/// mode bits; Windows reads the file's DACL (the CRT's stat() synthesizes
/// 0666 for every writable file, so mode bits there prove nothing).
///
void VerifyJwtSecretFileIsUserOnly(const std::string& secretPath)
{
    if (!genius::os::IsFileUserOnly(secretPath))
    {
        SPDLOG_ERROR("JWT secret file {} is accessible to non-owner accounts "
                     "— restrict it to user-only (POSIX: chmod 600; Windows: a "
                     "DACL granting only the service account), or deliver the "
                     "configured secret through GENIUS_JWT_SECRET.",
                     secretPath);
        std::exit(1);
    }
}

///
/// Get the directory containing the executable.
/// Delegates to the platform abstraction layer (os/${GENIUS_PLATFORM}/Platform.hpp).
///
std::string GetExecutableDir()
{
    return genius::os::GetExecutableDir();
}

///
/// Check if a file or directory exists.
///
bool PathExists(const std::string& path)
{
    struct stat s;
    return stat(path.c_str(), &s) == 0;
}

///
/// Read a file into a string. Returns empty string on failure.
///
std::string ReadFile(const std::string& path);

///
/// Load the JWT signing secret from environment variable or config file.
/// Priority: GENIUS_JWT_SECRET env var > ./data/jwt_secret file > generate
/// and persist. An existing configured key of at least 32 characters is
/// accepted as-is (B-H compatibility — the 64-hex shape is the generator's
/// own format, never a demand on pre-existing configuration); an existing
/// EMPTY or too-short file is an unsafe/incomplete object and fails closed.
/// The generated secret is 32 RAND_bytes rendered as 64 hex (A-10/WR-12:
/// the old fallback seeded the Mersenne Twister from a single 32-bit
/// random_device value — a 32-bit key space — and wrote the file
/// world-readable first, chmod'ing only after close). Generation or persistence failure exits in
/// EVERY mode: a server that cannot persist its signing key would silently
/// rotate it every restart, which is a configuration error, not a runtime
/// condition. Publication is private-at-create and publish-if-absent via
/// os::WritePrivateFile, and the resulting file's mode is verified
/// explicitly before the server runs.
///
void LoadJwtSecret()
{
    // Priority 1: Environment variable
    const char* envSecret = std::getenv("GENIUS_JWT_SECRET");
    if (envSecret != nullptr && envSecret[0] != '\0')
    {
        g_jwtSecret = envSecret;
        if (g_jwtSecret.size() >= kJwtSecretMinChars)
        {
            SPDLOG_INFO("JWT secret loaded from environment.");
            return;
        }
        SPDLOG_ERROR("GENIUS_JWT_SECRET is too short (minimum {} characters).",
                     kJwtSecretMinChars);
        std::exit(1);
    }

    // Priority 2: Config file — read FIRST (P-08/B-H): an existing file is
    // NEVER truncated or rewritten by the generation path. Absence is what
    // triggers generation; an existing object that is empty, too short, or
    // permissive fails closed instead.
    const std::string secretPath = g_exeDir + "/data/jwt_secret";
    std::string fileContent;
    if (PathExists(secretPath))
    {
        fileContent = ReadFile(secretPath);
        auto end = fileContent.find_last_not_of(" \t\r\n");
        if (end != std::string::npos)
        {
            fileContent.erase(end + 1);
        }
        else
        {
            fileContent.clear();
        }
        if (fileContent.empty())
        {
            SPDLOG_ERROR("JWT secret file {} exists but is empty or unreadable — "
                         "remove it to regenerate, or write a secret of at least "
                         "{} characters into it.",
                         secretPath, kJwtSecretMinChars);
            std::exit(1);
        }
        if (fileContent.size() < kJwtSecretMinChars)
        {
            SPDLOG_ERROR("JWT secret file {} is too short (minimum {} characters).",
                         secretPath, kJwtSecretMinChars);
            std::exit(1);
        }
        // B-H: the configured key's CONTENT is accepted as-is. The MODE is
        // verified separately — accepting the content never blesses an
        // unsafe mode.
        g_jwtSecret = fileContent;
        VerifyJwtSecretFileIsUserOnly(secretPath);
        SPDLOG_INFO("JWT secret loaded from config file.");
        return;
    }

    // Priority 3: generate a CSPRNG secret and publish it IF-ABSENT.
    unsigned char secretBytes[kJwtSecretByteLength] = {};
    if (RAND_bytes(secretBytes, static_cast<int>(sizeof(secretBytes))) != 1)
    {
        SPDLOG_ERROR("CSPRNG failure while generating the JWT signing secret — "
                     "refusing to run.");
        std::exit(1);
    }
    static constexpr char kHexChars[] = "0123456789abcdef";
    g_jwtSecret.clear();
    g_jwtSecret.reserve(kJwtSecretHexChars);
    for (unsigned char b : secretBytes)
    {
        g_jwtSecret += kHexChars[(b >> 4) & 0xF];
        g_jwtSecret += kHexChars[b & 0xF];
    }

    std::filesystem::path secretDir = std::filesystem::path(secretPath).parent_path();
    std::filesystem::create_directories(secretDir);

    switch (genius::os::WritePrivateFile(secretPath, g_jwtSecret))
    {
        case genius::os::PrivateFileResult::Created:
        {
            // Own-format completeness check — ONLY on the file this
            // generator just wrote: the published file must read back as
            // exactly the 64-hex secret just generated.
            if (ReadFile(secretPath) != g_jwtSecret)
            {
                SPDLOG_ERROR("JWT secret file {} did not read back as the "
                             "generated key — refusing to run.",
                             secretPath);
                std::exit(1);
            }
            break;
        }
        case genius::os::PrivateFileResult::Exists:
        {
            // Lost the race to a concurrent writer: the publish-if-absent
            // semantics guarantee the final pathname only ever appears
            // with COMPLETE contents, so the winner's key is re-read and
            // adopted — never this process's own candidate.
            fileContent = ReadFile(secretPath);
            auto end = fileContent.find_last_not_of(" \t\r\n");
            if (end != std::string::npos)
            {
                fileContent.erase(end + 1);
            }
            else
            {
                fileContent.clear();
            }
            if (fileContent.size() < kJwtSecretMinChars)
            {
                SPDLOG_ERROR("JWT secret file {} was published concurrently but "
                             "does not hold a usable secret — refusing to run.",
                             secretPath);
                std::exit(1);
            }
            g_jwtSecret = fileContent;
            break;
        }
        case genius::os::PrivateFileResult::Failed:
        default:
        {
            SPDLOG_ERROR("Failed to persist the generated JWT secret to {} — "
                         "refusing to run.",
                         secretPath);
            std::exit(1);
        }
    }

    // P-08/B-H: the mode verification covers every adopted key file —
    // freshly published or won from a concurrent writer.
    VerifyJwtSecretFileIsUserOnly(secretPath);
    SPDLOG_INFO("JWT secret generated and saved to {}", secretPath);
}

///
/// Load the deployment mode (D-03) from the GENIUS_DEPLOYMENT_MODE
/// environment variable. The mode is EXPLICIT server-side runtime
/// configuration — never inferred from build type, hostname, network address
/// or platform. Missing configuration defaults to Production (fail-safe:
/// fixture seeds never authorize themselves); an invalid configuration
/// rejects startup rather than booting silently as a weaker mode.
///
void LoadDeploymentMode()
{
    auto parsed = ParseDeploymentMode(std::getenv("GENIUS_DEPLOYMENT_MODE"));
    if (!parsed.has_value())
    {
        SPDLOG_ERROR("GENIUS_DEPLOYMENT_MODE must be one of: production, development, test");
        std::exit(1);
    }
    g_deploymentMode = parsed.value();
    SPDLOG_INFO("Deployment mode: {}", parsed.value() == DeploymentMode::Production
        ? "production" : (parsed.value() == DeploymentMode::Development ? "development" : "test"));
}

///
/// Consume the production administrator bootstrap credentials (P-05, B-C i).
/// main() — NOT the identity handler — reads GENIUS_ADMIN_EMAIL and
/// GENIUS_ADMIN_PASSWORD, registers both values in the service locator under
/// typed names, then clears them from the process environment via the os/
/// seam. The identity plugin resolves the credentials from the locator only;
/// children spawned later (the tunnel SubprocessManager worker) never
/// inherit the values.
///
void ConsumeAdminBootstrapSecrets(CServiceLocator& locator)
{
    const char* email = std::getenv("GENIUS_ADMIN_EMAIL");
    const char* password = std::getenv("GENIUS_ADMIN_PASSWORD");
    if (email != nullptr && email[0] != '\0')
    {
        g_adminBootstrapEmail = email;
    }
    if (password != nullptr && password[0] != '\0')
    {
        g_adminBootstrapPassword = password;
    }
    locator.RegisterService(
        gnus::hash::Fnv1a("AdminBootstrapEmail"), &g_adminBootstrapEmail);
    locator.RegisterService(
        gnus::hash::Fnv1a("AdminBootstrapPassword"), &g_adminBootstrapPassword);

    // P-05: consumed — clear both from the environment before any plugin
    // initialization or child-process spawn can inherit them.
    genius::os::ClearEnvVar("GENIUS_ADMIN_EMAIL");
    genius::os::ClearEnvVar("GENIUS_ADMIN_PASSWORD");

    if (g_deploymentMode == DeploymentMode::Production &&
        (g_adminBootstrapEmail.empty() || g_adminBootstrapPassword.empty()))
    {
        SPDLOG_INFO("Production bootstrap requires GENIUS_ADMIN_EMAIL and "
                     "GENIUS_ADMIN_PASSWORD to create the initial administrator — "
                     "no administrator will be created this boot.");
    }
}

std::string ReadFile(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open())
    {
        return {};
    }
    std::ostringstream contents;
    contents << file.rdbuf();
    return contents.str();
}

///
/// Infer MIME type from file extension.
///
std::string GetMimeType(const std::string& path)
{
    if (path.size() >= 5 && path.compare(path.size() - 5, 5, ".html") == 0)
    {
        return "text/html";
    }
    if (path.size() >= 4 && path.compare(path.size() - 4, 4, ".css") == 0)
    {
        return "text/css";
    }
    if (path.size() >= 3 && path.compare(path.size() - 3, 3, ".js") == 0)
    {
        return "application/javascript";
    }
    if (path.size() >= 5 && path.compare(path.size() - 5, 5, ".json") == 0)
    {
        return "application/json";
    }
    return "text/plain";
}

///
/// HTTP session — handles one request and sends a response
///
class HttpSession : public std::enable_shared_from_this<HttpSession>
{
    tcp::socket                          m_socket;
    beast::flat_buffer                   m_buffer;
    http::request<http::string_body>     m_request;
    http::response<http::string_body>    m_response;

public:
    explicit HttpSession(tcp::socket socket)
        : m_socket(std::move(socket))
    {
    }

    void Start()
    {
        ReadRequest();
    }

private:
    void ReadRequest()
    {
        auto self = shared_from_this();

        http::async_read(m_socket, m_buffer, m_request,
            [self](beast::error_code ec, std::size_t)
            {
                if (!ec)
                {
                    self->HandleRequest();
                }
            });
    }

    void SetCorsHeaders()
    {
        // A-22/IN-02: Production never emits an origin grant — the origin
        // is fronted by the CF Access gate and serves same-origin clients,
        // so a wildcard Access-Control-Allow-Origin would let any origin
        // read authenticated responses. Development/Test keep the
        // permissive posture for the local Flutter run. No new env var:
        // the deployment mode (D-03) already carries the distinction.
        if (g_deploymentMode != DeploymentMode::Production)
        {
            m_response.set(http::field::access_control_allow_origin, "*");
        }
        m_response.set(http::field::access_control_allow_methods,
                       "GET, POST, PUT, PATCH, DELETE, OPTIONS");
        m_response.set(http::field::access_control_allow_headers,
                       "Content-Type, Authorization, "
                       "X-Tenant-Id, X-Organization-Id, X-Location-Id, "
                       "Idempotency-Key, Accept, "
                       "CF-Access-Client-Id, CF-Access-Client-Secret");
        m_response.set(http::field::access_control_max_age, "86400");
    }

    void HandleRequest()
    {
        m_response.version(m_request.version());
        m_response.set(http::field::server, "Genius AI Boss");
        m_response.keep_alive(false);
        SetCorsHeaders();

        const std::string fullTarget = std::string(m_request.target());
        const std::string method = std::string(m_request.method_string());

        // Strip query string for routing — handlers match on path only
        auto queryPos = fullTarget.find('?');
        const std::string target = (queryPos != std::string::npos)
            ? fullTarget.substr(0, queryPos)
            : fullTarget;

        // Retain the query string for handlers (paging limit/cursor) — never
        // appended to target; generated by-ID handlers extract IDs from the path
        const std::string queryString = (queryPos != std::string::npos)
            ? fullTarget.substr(queryPos + 1)
            : std::string();

        // Handle CORS preflight
        if (method == "OPTIONS")
        {
            m_response.result(http::status::no_content);
            m_response.prepare_payload();
            WriteResponse();
            return;
        }

        if (target == "/health" && method == "GET")
        {
            m_response.set(http::field::content_type, "application/json");
            m_response.result(http::status::ok);
            m_response.body() = "{\"status\":\"ok\"}";
        }
        else if (method == "GET" && (target == "/swagger" || target == "/swagger/"))
        {
            ServeStaticFile(g_exeDir + "/swagger/index.html");
        }
        else if (method == "GET" && target == "/swagger/specs")
        {
            // List available spec files in the json/ directory
            std::string jsonDir = g_exeDir + "/json";
            std::string jsonList = "[";
            bool first = true;
            for (const auto& entry : std::filesystem::directory_iterator(jsonDir))
            {
                if (entry.path().extension() == ".json")
                {
                    if (!first) jsonList += ",";
                    jsonList += "\"" + entry.path().filename().string() + "\"";
                    first = false;
                }
            }
            jsonList += "]";
            m_response.set(http::field::content_type, "application/json");
            m_response.result(http::status::ok);
            m_response.body() = jsonList;
        }
        else if (method == "GET" && target.compare(0, 15, "/swagger/specs/") == 0)
        {
            std::string filename = target.substr(15);
            // Prevent directory traversal
            if (filename.find("..") == std::string::npos)
            {
                ServeStaticFile(g_exeDir + "/json/" + filename);
            }
            else
            {
                m_response.set(http::field::content_type, "application/json");
                m_response.result(http::status::bad_request);
                m_response.body() = "{\"error\":\"invalid path\"}";
            }
        }
        else
        {
            m_response.set(http::field::content_type, "application/json");
            std::string body = m_request.body();

            // Build request context
            RequestContext ctx;
            ctx.queryString = queryString;
            // Idempotency-Key rides to handlers so payment creates can dedupe
            // client retries (string lookup — beast's field enum has no entry
            // for this header; name matching is case-insensitive)
            ctx.idempotencyKey = std::string(m_request["Idempotency-Key"]);

            // Paths that do not require JWT authentication
            const bool isUnauthenticatedPath =
                (method == "POST" && target == "/api/v1/auth/login") ||
                (method == "POST" && target == "/api/v1/auth/refresh") ||
                (method == "POST" && target == "/api/v1/auth/pin-login");

            if (!isUnauthenticatedPath)
            {
                // JWT middleware — require valid Bearer token
                std::string authHeader;
                auto authIt = m_request.find(http::field::authorization);
                if (authIt != m_request.end())
                {
                    authHeader = std::string(authIt->value());
                }

                constexpr size_t kBearerPrefixLen = 7; // length of "Bearer "
                if (authHeader.size() <= kBearerPrefixLen ||
                    authHeader.compare(0, kBearerPrefixLen, "Bearer ") != 0)
                {
                    m_response.result(http::status::unauthorized);
                    m_response.body() =
                        R"({"error":{"code":"UNAUTHORIZED","message":"Missing or invalid Authorization header"}})";
                    m_response.prepare_payload();
                    WriteResponse();
                    return;
                }

                std::string token = authHeader.substr(kBearerPrefixLen);

                if (!ValidateJwtToken(token, g_jwtSecret, ctx))
                {
                    m_response.result(http::status::unauthorized);
                    m_response.body() =
                        R"({"error":{"code":"INVALID_TOKEN","message":"Token is invalid or expired"}})";
                    m_response.prepare_payload();
                    WriteResponse();
                    return;
                }

                // Per-request enforcement (D-05 items 4/10): a signature-valid
                // token is necessary but not sufficient — the credential
                // must be access-TYPED (a refresh credential is never an
                // API capability, A-07/IN-06) and the session record must
                // be live with the token's sid, the account active, and the
                // permissions re-resolved from the LIVE role records (A-05:
                // revocation bites on the NEXT authenticated request). The
                // deny reuses the byte-identical INVALID_TOKEN envelope —
                // no session-state oracle. This gate covers every
                // authenticated path INCLUDING logout (the carve-out list
                // above admits only login and refresh): a superseded token
                // 401s before auth_logout runs, so a stale device can never
                // revoke its successor's session. identity owns the rule
                // (the helper), base only enforces it (SEC-06).
                if (g_storageEngine == nullptr ||
                    ctx.tokenType != kTokenTypeAccess ||
                    !ValidateSessionAndResolvePermissions(ctx, *g_storageEngine, ctx.permissions))
                {
                    m_response.result(http::status::unauthorized);
                    m_response.body() =
                        R"({"error":{"code":"INVALID_TOKEN","message":"Token is invalid or expired"}})";
                    m_response.prepare_payload();
                    WriteResponse();
                    return;
                }
            }

            // Dispatch containment (A-17/WR-13): a handler throw must not
            // terminate the single-threaded server. The typed fallback reuses
            // the existing STORAGE_ERROR envelope paired with an explicit
            // InternalError category (D-06); no new error code, no oracle.
            auto dispatch = [&]() -> HandlerResult
            {
                try
                {
                    return g_pluginManager->RouteTyped(ctx, method, target, body);
                }
                catch (...)
                {
                    SPDLOG_ERROR("Unhandled exception in handler dispatch ({} {})", method, target);
                    return HandlerResult::Failure(
                        ResultCategory::InternalError,
                        R"({"error":{"code":"STORAGE_ERROR","message":"Failed to store entity"}})");
                }
            };
            const HandlerResult result = dispatch();

            const bool noHandler =
                result.GetBody().empty() && (result.IsLegacy() || result.GetCategory() == ResultCategory::NotFound);
            if (noHandler)
            {
                m_response.result(http::status::not_found);
                // IN-02: build the body through nlohmann so the request
                // target is JSON-escaped — raw interpolation breaks the
                // document on '"' or '\' in the path and reflects raw
                // path bytes into the response
                m_response.body() =
                    nlohmann::json{{"error", "no handler found for path: " + target}}.dump();
            }
            else
            {
                // Typed results carry their semantic category and success
                // variant; the transport adapter is the single place that
                // translates them to an HTTP status (legacy handlers go
                // through the deprecated body-based mapping there).
                m_response.result(genius::os::HttpStatusForResult(result));
                m_response.body() = result.GetBody();
            }
        }

        m_response.prepare_payload();
        WriteResponse();
    }

    void ServeStaticFile(const std::string& relativePath)
    {
        std::string content = ReadFile(relativePath);
        if (content.empty())
        {
            m_response.set(http::field::content_type, "application/json");
            m_response.result(http::status::not_found);
            m_response.body() = "{\"error\":\"file not found: " + relativePath + "\"}";
            return;
        }

        m_response.set(http::field::content_type, GetMimeType(relativePath));
        m_response.result(http::status::ok);
        m_response.body() = std::move(content);
    }

    void WriteResponse()
    {
        auto self = shared_from_this();

        http::async_write(m_socket, m_response,
            [self](beast::error_code ec, std::size_t)
            {
                self->m_socket.shutdown(tcp::socket::shutdown_send, ec);
            });
    }
};

///
/// HTTP server — accepts connections and spawns sessions
///
class HttpServer
{
    tcp::acceptor      m_acceptor;

public:
    HttpServer(net::io_context& ioc, const std::string& host, unsigned short port)
        : m_acceptor(ioc)
    {
        beast::error_code ec;

        // Parse address and create endpoint
        auto addr = net::ip::make_address(host, ec);
        if (ec)
        {
            SPDLOG_ERROR("Invalid address '{}': {}", host, ec.message());
            return;
        }
        tcp::endpoint endpoint(addr, port);

        m_acceptor.open(endpoint.protocol(), ec);
        if (ec)
        {
            SPDLOG_ERROR("Failed to open acceptor: {}", ec.message());
            return;
        }

        m_acceptor.set_option(net::socket_base::reuse_address(true), ec);
        m_acceptor.bind(endpoint, ec);
        if (ec)
        {
            SPDLOG_ERROR("Failed to bind to {}:{} — {}", host, port, ec.message());
            return;
        }

        m_acceptor.listen(net::socket_base::max_listen_connections, ec);
        if (ec)
        {
            SPDLOG_ERROR("Failed to listen: {}", ec.message());
            return;
        }
    }

    void Start()
    {
        AcceptLoop();
    }

    void Stop()
    {
        beast::error_code ec;
        m_acceptor.close(ec);
    }

private:
    void AcceptLoop()
    {
        m_acceptor.async_accept(
            [this](beast::error_code ec, tcp::socket socket)
            {
                if (!ec)
                {
                    std::make_shared<HttpSession>(std::move(socket))->Start();
                }

                if (m_acceptor.is_open())
                {
                    AcceptLoop();
                }
            });
    }
};

} // namespace

int main(int argc, char* argv[])
{
    g_exeDir = GetExecutableDir();

    // Plugin directory: search upward from exeDir for a plugins/ directory
    std::string pluginDir;
    {
        std::string dir = g_exeDir;
        for (int i = 0; i < 10; ++i)
        {
            if (PathExists(dir + "/plugins"))
            {
                pluginDir = dir + "/plugins";
                break;
            }
            auto pos = dir.rfind('/');
            if (pos == std::string::npos || pos == 0)
            {
                break;
            }
            dir = dir.substr(0, pos);
        }
        if (pluginDir.empty())
        {
            pluginDir = g_exeDir + "/plugins";
        }
    }
    std::string host       = "127.0.0.1";
    unsigned short port    = 3000;

    // Parse positional args (skip flags)
    spdlog::level::level_enum logLevel = spdlog::level::info;
    int positionalIdx = 0;

    for (int i = 1; i < argc; ++i)
    {
        std::string arg(argv[i]);
        if (arg == "--debug")
        {
            logLevel = spdlog::level::debug;
        }
        else if (positionalIdx == 0)
        {
            pluginDir = arg;
            ++positionalIdx;
        }
        else if (positionalIdx == 1)
        {
            host = arg;
            ++positionalIdx;
        }
        else if (positionalIdx == 2)
        {
            port = static_cast<unsigned short>(std::atoi(argv[i]));
            ++positionalIdx;
        }
    }

    InitLogging(logLevel);

    SPDLOG_INFO("Starting Genius AI Boss server...");
    SPDLOG_INFO("Plugin directory: {}", pluginDir);

    net::io_context ioc;

    // Load JWT signing secret (from env var, config file, or generate)
    LoadJwtSecret();

    // Load the explicit deployment mode (D-03: missing -> Production,
    // invalid -> exit; never inferred from build/host/platform)
    LoadDeploymentMode();

    // Create service locator and register PluginManager
    CServiceLocator serviceLocator;
    PluginManager pluginManager;
    g_pluginManager = &pluginManager;
    serviceLocator.RegisterService(gnus::hash::Fnv1a("PluginManager"), &pluginManager);
    serviceLocator.RegisterService(gnus::hash::Fnv1a("JwtSecret"), &g_jwtSecret);
    serviceLocator.RegisterService(gnus::hash::Fnv1a("DeploymentMode"), &g_deploymentMode);

    // P-05: consume the production bootstrap credentials from the
    // environment and clear them BEFORE any plugin initialization or
    // child-process spawn — the identity plugin reads them from the locator.
    ConsumeAdminBootstrapSecrets(serviceLocator);

    // Create and register the RocksDB storage engine (owned here, self-contained
    // in the scaffold). Registered under Fnv1a("StorageEngine") for domain plugins
    // to resolve via the service locator.
    const std::string dbPath = g_exeDir + "/data/db";
    std::filesystem::create_directories(dbPath);

    auto storageResult = RocksDBEngine::Create(dbPath);
    if (!storageResult.has_value())
    {
        SPDLOG_ERROR("Failed to create storage engine at {}", dbPath);
        return 1;
    }
    auto storageEngine = std::move(storageResult.value());
    serviceLocator.RegisterService(
        gnus::hash::Fnv1a("StorageEngine"), storageEngine.get());
    // The middleware's per-request session/permission reads resolve through
    // the SAME registered engine instance the plugins use.
    g_storageEngine = storageEngine.get();
    SPDLOG_INFO("Storage engine initialized at {}", dbPath);

    SPDLOG_INFO("Loading plugins from {}...", pluginDir);
    pluginManager.LoadAllPlugins(pluginDir);

    SPDLOG_INFO("Loaded {} plugin(s).", pluginManager.GetPluginCount());

    SPDLOG_INFO("Initializing plugins...");
    pluginManager.InitializeAll(serviceLocator);

    SPDLOG_INFO("{} handler(s) registered.", pluginManager.GetHandlerCount());

    HttpServer httpServer(ioc, host, port);
    httpServer.Start();

    SPDLOG_INFO("Listening on http://{}:{}", host, port);
    SPDLOG_INFO("Server running. Press Ctrl+C to stop.");

    net::signal_set signals(ioc, SIGINT, SIGTERM);
    signals.async_wait(
        [&](beast::error_code ec, int signalNumber)
        {
            SPDLOG_INFO("Received signal {}, shutting down...", signalNumber);
            httpServer.Stop();
            ioc.stop();
        });

    ioc.run();

    SPDLOG_INFO("Shutting down plugins...");
    pluginManager.ShutdownAll(
        [&storageEngine]
        {
            storageEngine->ClearChangeCallbacks();
        });

    SPDLOG_INFO("Goodbye.");
    return 0;
}
