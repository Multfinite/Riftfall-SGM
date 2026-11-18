#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace riftfall::sgm::cli {

// Коды возврата — реестр {} (`HYAI-CLI-28`). Произвольные коды запрещены.
enum ExitCode : int {
    kOk = 0,
    kCheckFailed = 1,
    kUsage = 2,
    kPreconditionFailed = 3,
    kExternalDown = 4,
    kForbidden = 5,
    kTimeout = 124,
    kInterrupted = 130,
    kTerminated = 143,
};

struct Options {
    std::string host{"127.0.0.1"};
    std::uint16_t port{19120};
    std::string dataDir{".sgm-data"};
    std::string shmFile;
    bool json{false};
    std::string lang{"en"};
};

// Результат команды: код, имя и полезная нагрузка в виде JSON-фрагмента.
struct CommandResult {
    int code{kOk};
    std::string command;
    std::string message;
    std::string dataJson{"{}"};
    std::vector<std::pair<std::string, std::string>> errors; // (code, message)
};

CommandResult run_status(const Options& options);
CommandResult run_doctor(const Options& options);

std::string commands_json();
std::string help_text();
void emit(const CommandResult& result, const Options& options);

} // namespace riftfall::sgm::cli
