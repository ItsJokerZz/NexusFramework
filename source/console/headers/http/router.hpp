#pragma once

void route_request();

bool has_route(std::string_view path);

nlohmann::json call_command(const std::string &path, nlohmann::json params = nlohmann::json::object());
bool command_failed(const nlohmann::json &answer);
std::string command_error(const nlohmann::json &answer);

constexpr unsigned TARGET_LOCK_TIMEOUT_MS = 10'000;

bool target_lock_acquire(unsigned timeout_ms);
void target_lock_release();

std::string target_busy_detail();

void api_metrics_record(double latency_us);
void api_metrics_snapshot(uint64_t *requests, double *latency_us,
                          double *uptime_s);
