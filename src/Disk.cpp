#include "Disk.hpp"

#include <Geode/loader/Mod.hpp>
#include <Geode/utils/file.hpp>
#include <asp/fs/std.hpp>

using namespace geode::prelude;

// Geode 6: its file functions take asp::fs::Path (UTF-8 inside), made here from the mod's std::filesystem paths
// through their wide form, and give FileError: as text, as the mod has its errors.
namespace disk {

namespace {

asp::fs::Path pathOf(std::filesystem::path const& path) {
    return asp::fs::Path::fromStdPath(path);
}

template <class T>
Result<T> textError(Result<T, file::FileError> res) {
    if (res.isErr()) return Err(res.unwrapErr().toString());
    if constexpr (std::is_void_v<T>) return Ok();
    else return Ok(std::move(res).unwrap());
}

// The kind asp gives a system error (on Windows: asp's kindFromWinError); the temporary file not put in place has it too.
Fault faultOf(file::FileError const& error) {
    using Kind = asp::fs::ErrorKind;
    if (error.value() == file::FileError::Unknown) return Fault::Other;
    switch (error.m_error.kind()) {
        case Kind::StorageFull:
        case Kind::QuotaExceeded:
        case Kind::FileTooLarge:
        case Kind::WriteZero: return Fault::Full;
        case Kind::PermissionDenied:
        case Kind::ReadOnlyFilesystem: return Fault::NoAccess;
        case Kind::ResourceBusy: return Fault::Busy;
        case Kind::OutOfMemory: return Fault::Memory;
        default: return Fault::Other;
    }
}

}

Fault faultOf(std::error_code const& ec) {
    // On Windows std::filesystem gives the system's own error codes (winerror.h, not taken in here).
    constexpr int ACCESS_DENIED = 5, WRITE_PROTECT = 19, SHARING_VIOLATION = 32, LOCK_VIOLATION = 33, DISK_FULL = 112;
    if (ec.category() != std::system_category()) return Fault::Other;
    switch (ec.value()) {
        case SHARING_VIOLATION:
        case LOCK_VIOLATION: return Fault::Busy;
        case ACCESS_DENIED:
        case WRITE_PROTECT: return Fault::NoAccess;
        case DISK_FULL: return Fault::Full;
        default: return Fault::Other;
    }
}

std::filesystem::path saveDir() {
    return Mod::get()->getSaveDir().toStdPath().unwrapOr(std::filesystem::path());
}

Result<ByteVector> readBinary(std::filesystem::path const& path, Fault* fault) {
    auto res = file::readBinary(pathOf(path));
    if (res.isErr() && fault) *fault = faultOf(res.unwrapErr());
    return textError(std::move(res));
}

Result<std::string> readString(std::filesystem::path const& path) {
    return textError(file::readString(pathOf(path)));
}

Result<matjson::Value> readJson(std::filesystem::path const& path) {
    return file::readJson(pathOf(path));
}

Result<> writeBinary(std::filesystem::path const& path, ByteSpan data) {
    return textError(file::writeBinary(pathOf(path), data));
}

Result<> writeString(std::filesystem::path const& path, std::string_view data) {
    return textError(file::writeString(pathOf(path), data));
}

Result<> writeBinarySafe(std::filesystem::path const& path, ByteSpan data, Fault* fault) {
    auto res = file::writeBinarySafe(pathOf(path), data);
    if (res.isErr() && fault) *fault = faultOf(res.unwrapErr());
    return textError(std::move(res));
}

Result<> writeStringSafe(std::filesystem::path const& path, std::string_view data) {
    return textError(file::writeStringSafe(pathOf(path), data));
}

std::string pathString(std::filesystem::path const& path) {
    return pathOf(path).string();
}

std::filesystem::path pathFromString(std::string const& utf8) {
    return asp::fs::Path(utf8).toStdPath().unwrapOr(std::filesystem::path());
}

}
