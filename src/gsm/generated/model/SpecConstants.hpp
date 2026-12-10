/**
 * @file       SpecConstants.hpp
 * @brief      Auto-generated spec-derived constants for GSM API
 * @date       auto-generated
 *
 * DO NOT EDIT — regenerated from gsm_openapi.json
 *
 * One source of truth for values the plugin stubs and the domain
 * services share: schema vocabularies, schema field and
 * required-field lists, and list query bounds, all read from the
 * spec at generation time.
 */

#ifndef JOBS_SPEC_CONSTANTS_HPP
#define JOBS_SPEC_CONSTANTS_HPP

#include <array>
#include <cstdint>
#include <string_view>

namespace JobsSpec
{

/// Error fields (components.schemas.Error.properties)
inline constexpr std::array<std::string_view, 2> kErrorFields = { "code", "message" };

/// Error required fields (components.schemas.Error.required)
inline constexpr std::array<std::string_view, 2> kErrorRequired = { "code", "message" };

/// Evidence fields (components.schemas.Evidence.properties)
inline constexpr std::array<std::string_view, 9> kEvidenceFields = { "id", "job_id", "kind", "sha256", "payload_path", "metadata", "captured_at", "created_at", "updated_at" };

/// Evidence required fields (components.schemas.Evidence.required)
inline constexpr std::array<std::string_view, 6> kEvidenceRequired = { "id", "job_id", "kind", "sha256", "created_at", "updated_at" };

/// EvidenceKind vocabulary (components.schemas.EvidenceKind.enum)
inline constexpr std::array<std::string_view, 6> kEvidenceKindValues = { "agent_log", "git_diff", "commit", "test_result", "build_log", "artifact" };

/// Job fields (components.schemas.Job.properties)
inline constexpr std::array<std::string_view, 10> kJobFields = { "id", "title", "repo_url", "base_ref", "head_ref", "status", "agent", "supervisor", "created_at", "updated_at" };

/// Job required fields (components.schemas.Job.required)
inline constexpr std::array<std::string_view, 6> kJobRequired = { "id", "title", "repo_url", "status", "created_at", "updated_at" };

/// JobCreate fields (components.schemas.JobCreate.properties)
inline constexpr std::array<std::string_view, 6> kJobCreateFields = { "title", "repo_url", "base_ref", "head_ref", "agent", "supervisor" };

/// JobCreate required fields (components.schemas.JobCreate.required)
inline constexpr std::array<std::string_view, 2> kJobCreateRequired = { "title", "repo_url" };

/// JobStatus vocabulary (components.schemas.JobStatus.enum)
inline constexpr std::array<std::string_view, 7> kJobStatusValues = { "queued", "in_progress", "awaiting_review", "approved", "rejected", "reported", "failed" };

/// JobUpdate fields (components.schemas.JobUpdate.properties)
inline constexpr std::array<std::string_view, 3> kJobUpdateFields = { "status", "head_ref", "supervisor" };

/// Report fields (components.schemas.Report.properties)
inline constexpr std::array<std::string_view, 10> kReportFields = { "id", "job_id", "status", "manifest_sha256", "signature", "signing_key_id", "evidence_ids", "review_ids", "created_at", "updated_at" };

/// Report required fields (components.schemas.Report.required)
inline constexpr std::array<std::string_view, 6> kReportRequired = { "id", "job_id", "status", "manifest_sha256", "created_at", "updated_at" };

/// ReportCreate fields (components.schemas.ReportCreate.properties)
inline constexpr std::array<std::string_view, 2> kReportCreateFields = { "evidence_ids", "review_ids" };

/// ReportStatus vocabulary (components.schemas.ReportStatus.enum)
inline constexpr std::array<std::string_view, 4> kReportStatusValues = { "draft", "signed", "published", "revoked" };

/// Review fields (components.schemas.Review.properties)
inline constexpr std::array<std::string_view, 8> kReviewFields = { "id", "job_id", "decision", "reviewer", "comment", "evidence_ids", "created_at", "updated_at" };

/// Review required fields (components.schemas.Review.required)
inline constexpr std::array<std::string_view, 6> kReviewRequired = { "id", "job_id", "decision", "reviewer", "created_at", "updated_at" };

/// ReviewCreate fields (components.schemas.ReviewCreate.properties)
inline constexpr std::array<std::string_view, 4> kReviewCreateFields = { "decision", "reviewer", "comment", "evidence_ids" };

/// ReviewCreate required fields (components.schemas.ReviewCreate.required)
inline constexpr std::array<std::string_view, 2> kReviewCreateRequired = { "decision", "reviewer" };

/// ReviewDecision vocabulary (components.schemas.ReviewDecision.enum)
inline constexpr std::array<std::string_view, 3> kReviewDecisionValues = { "approve", "reject", "flag" };

/// listJobs limit bounds (paths./api/v1/jobs.get.parameters)
inline constexpr std::uint64_t kListJobsLimitDefault = 50; inline constexpr std::uint64_t kListJobsLimitMin = 1; inline constexpr std::uint64_t kListJobsLimitMax = 100;

/// listJobs offset bounds (paths./api/v1/jobs.get.parameters)
inline constexpr std::uint64_t kListJobsOffsetDefault = 0; inline constexpr std::uint64_t kListJobsOffsetMin = 0;

} // namespace JobsSpec

#endif // JOBS_SPEC_CONSTANTS_HPP
