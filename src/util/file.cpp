#include "util/file.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>

#include <fcntl.h>
#include <unistd.h>

namespace srtgw
{
bool replaceFile(std::string const& path, std::string const& text, std::string* error)
{
    auto const temporary = path + ".tmp";
    int const fd = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
    if (fd < 0)
    {
        *error = "cannot write " + temporary + ": " + std::strerror(errno);
        return false;
    }
    std::size_t done = 0;
    bool ok = true;
    while (ok && done < text.size())
    {
        auto const n = ::write(fd, text.data() + done, text.size() - done);
        if (n > 0)
        {
            done += static_cast<std::size_t>(n);
        }
        else if (n == 0 || errno != EINTR)
        {
            ok = false;
        }
    }
    ok = ok && ::fsync(fd) == 0;
    int const reason = errno;
    ::close(fd);
    if (!ok)
    {
        *error = "cannot write " + temporary + ": " + std::strerror(reason);
        ::unlink(temporary.c_str());
        return false;
    }
    if (std::rename(temporary.c_str(), path.c_str()) != 0)
    {
        *error = "cannot replace " + path + ": " + std::strerror(errno);
        return false;
    }
    return true;
}
} // namespace srtgw
