#include <cerrno>
#include <cstddef>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <unistd.h>

namespace INF8503::qdma {

int openDevice(const char *devicePath)
{
    const int fileDescriptor = open(devicePath, O_RDWR);

    if (fileDescriptor < 0) {
        std::cerr << "Unable to open QDMA device " << devicePath << ": " << std::strerror(errno) << '\n';
    }

    return fileDescriptor;
}

void closeDevice(int fileDescriptor)
{
    if (fileDescriptor >= 0) {
        close(fileDescriptor);
    }
}

bool writeDevice(int fileDescriptor, off_t address, const void *data, std::size_t size)
{
    if (lseek(fileDescriptor, address, SEEK_SET) < 0) {
        std::cerr << "QDMA seek failed: " << std::strerror(errno) << '\n';
        return false;
    }

    const ssize_t written = write(fileDescriptor, data, size);

    if (written != static_cast<ssize_t>(size)) {
        std::cerr << "QDMA write failed: " << std::strerror(errno) << '\n';
        return false;
    }

    return true;
}

bool readDevice(int fileDescriptor, off_t address, void *data, std::size_t size)
{
    if (lseek(fileDescriptor, address, SEEK_SET) < 0) {
        std::cerr << "QDMA seek failed: " << std::strerror(errno) << '\n';
        return false;
    }

    const ssize_t received = read(fileDescriptor, data, size);

    if (received != static_cast<ssize_t>(size)) {
        std::cerr << "QDMA read failed: " << std::strerror(errno) << '\n';
        return false;
    }

    return true;
}

} // namespace INF8503::qdma