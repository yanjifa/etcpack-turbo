// SPDX-License-Identifier: Apache-2.0
#include "etcpack.hpp"

#include <cerrno>
#include <cstring>
#include <cstdlib>
#include <sstream>
#include <fstream>
#include <stdexcept>
#include <sys/wait.h>
#include <unistd.h>

namespace ep {
ProcessResult run_process(const std::vector<std::string>& arguments, const fs::path& cwd,
                          const std::function<void(const std::string&)>& on_output) {
    if (arguments.empty()) throw std::runtime_error("empty process arguments");
    auto command = arguments;
    if (command[0] == "convert" || command[0] == "composite") {
        // ImageMagick 7 needs only magick; retain the ImageMagick 6 fallback.
        std::istringstream paths(std::getenv("PATH") ? std::getenv("PATH") : "");
        std::string directory;
        while (std::getline(paths, directory, ':')) {
            const auto executable = (fs::path(directory.empty() ? "." : directory) / "magick").string();
            if (access(executable.c_str(), X_OK) != 0) continue;
            if (command[0] == "convert") command.erase(command.begin());
            command.insert(command.begin(), executable);
            break;
        }
    }
    std::vector<char*> argv;
    for (const auto& argument : command) argv.push_back(const_cast<char*>(argument.c_str()));
    argv.push_back(nullptr);
    int output[2];
    if (pipe(output) != 0) throw std::runtime_error(std::strerror(errno));
    const pid_t pid = fork();
    if (pid == -1) {
        close(output[0]); close(output[1]);
        throw std::runtime_error(std::strerror(errno));
    }
    if (pid == 0) {
        close(output[0]);
        dup2(output[1], STDOUT_FILENO);
        dup2(output[1], STDERR_FILENO);
        close(output[1]);
        if (!cwd.empty() && chdir(cwd.c_str()) != 0) _exit(126);
        execvp(argv[0], argv.data());
        _exit(127);
    }
    close(output[1]);
    ProcessResult result;
    char buffer[8192];
    for (;;) {
        const ssize_t count = read(output[0], buffer, sizeof(buffer));
        if (count > 0) {
            result.output.append(buffer, static_cast<std::size_t>(count));
            if (on_output) on_output(std::string(buffer, static_cast<std::size_t>(count)));
        }
        else if (count == -1 && errno == EINTR) continue;
        else break;
    }
    close(output[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) == -1) {
        if (errno != EINTR) throw std::runtime_error(std::strerror(errno));
    }
    result.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    return result;
}

Bytes read_bytes(const fs::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) throw std::runtime_error("Could not open " + path.string());
    const auto length = input.tellg();
    if (length < 0) throw std::runtime_error("Could not measure " + path.string());
    Bytes bytes(static_cast<std::size_t>(length));
    input.seekg(0);
    if (!bytes.empty() && !input.read(reinterpret_cast<char*>(bytes.data()), length))
        throw std::runtime_error("Could not read " + path.string());
    return bytes;
}

void write_bytes(const fs::path& path, const Bytes& bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output || (!bytes.empty() && !output.write(reinterpret_cast<const char*>(bytes.data()),
                                                   static_cast<std::streamsize>(bytes.size()))))
        throw std::runtime_error("Could not write " + path.string());
}
} // namespace ep
