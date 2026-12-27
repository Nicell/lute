#include "lute/compile.h"

#include "lute/options.h"
#include "lute/process.h"

#include "uv.h"
#include "zlib.h"

#include <cstring>
#ifdef __APPLE__
#include <copyfile.h>
#include <cstdio>
#include <memory>
#include <unistd.h>
#else
#include <filesystem>
#endif
#include <fstream>
#include <string>
#include <type_traits>
#include <utility>

#ifndef _WIN32
#include <sys/stat.h>
#endif

const char MAGIC_FLAG[] = "LUTEBYTE";
const size_t MAGIC_FLAG_SIZE = sizeof(MAGIC_FLAG) - 1;

LuteExePayload::LuteExePayload(LuteReporter& reporter)
    : reporter(reporter)
{
}

void LuteExePayload::add(const std::string& bundlePath, const std::string& sourcePath)
{
    // First file added becomes the entry point
    if (filePaths.empty())
        entryPointPath = bundlePath;

    // Store the source path for reading files
    filePaths.push_back(sourcePath);

    // Map source path to bundle path
    sourceToBundlePath[sourcePath] = bundlePath;
}

void LuteExePayload::setLuauConfig(const Luau::DenseHashMap<std::string, std::string>& configs)
{
    luauConfigFiles = configs;
}

std::optional<LuteEncodeResult> LuteExePayload::encode()
{
    // Encoding an empty payload is an error
    if (filePaths.empty())
    {
        reporter.reportError("Encode failed: No files added to payload");
        return std::nullopt;
    }

    LuteEncodeResult result;
    // Step 1: Build uncompressed bundle
    // Format: [num_config_entries][config entries...][file entries...]
    std::string uncompressedBundle;

    // Step 1a: Write .luaurc config files first
    uint32_t numConfigEntries = static_cast<uint32_t>(luauConfigFiles.size());
    uncompressedBundle.append(reinterpret_cast<const char*>(&numConfigEntries), sizeof(uint32_t));

    for (const auto& [configPath, configContent] : luauConfigFiles)
    {
        // Append path_length field (uint32_t, 4 bytes)
        uint32_t pathLength = static_cast<uint32_t>(configPath.size());
        uncompressedBundle.append(reinterpret_cast<const char*>(&pathLength), sizeof(uint32_t));

        // Append path_val field (variable length)
        uncompressedBundle.append(configPath);

        // Append luaurc_length field (uint32_t, 4 bytes)
        uint32_t luaurcLength = static_cast<uint32_t>(configContent.size());
        uncompressedBundle.append(reinterpret_cast<const char*>(&luaurcLength), sizeof(uint32_t));

        // Append luaurc_contents field (variable length)
        uncompressedBundle.append(configContent);
    }

    // Step 1b: Write bytecode files
    for (const auto& sourcePath : filePaths)
    {
        // Get the bundle path (rooted path for the bundle)
        const std::string* bundlePathPtr = sourceToBundlePath.find(sourcePath);
        const std::string& bundlePath = bundlePathPtr ? *bundlePathPtr : sourcePath;

        // Read source file from disk using absolute source path
        std::optional<std::string> source = readFile(sourcePath);
        if (!source)
        {
            reporter.formatError("Encode failed: Could not read file '%s'\n", sourcePath.c_str());
            return std::nullopt;
        }

        // Compile Luau source to bytecode
        std::string bytecode = Luau::compile(*source, copts());
        if (bytecode.empty())
        {
            reporter.formatError("Encode failed: Could not compile file '%s' to bytecode", sourcePath.c_str());
            return std::nullopt;
        }

        // Append path_length field (uint32_t, 4 bytes) - use bundle path
        uint32_t pathLength = static_cast<uint32_t>(bundlePath.size());
        uncompressedBundle.append(reinterpret_cast<const char*>(&pathLength), sizeof(uint32_t));

        // Append path_string field (variable length) - use bundle path
        uncompressedBundle.append(bundlePath);

        // Append bytecode_size field (uint64_t, 8 bytes)
        uint64_t bytecodeSize = bytecode.size();
        uncompressedBundle.append(reinterpret_cast<const char*>(&bytecodeSize), sizeof(uint64_t));

        // Append bytecode_data field (variable length)
        uncompressedBundle.append(bytecode);
        filePathToBytecode[bundlePath] = std::move(bytecode);
    }

    // Step 2: Compress the bundled bytecode using zlib
    uLong uncompressedSize = uncompressedBundle.size();

    // Calculate maximum possible compressed size
    uLong compressedSize = compressBound(uncompressedSize);
    // Write directly into the payload, leaving room for the trailer.
    constexpr size_t fixed = 2 * sizeof(uint64_t) + 2 * sizeof(uint32_t) + MAGIC_FLAG_SIZE;
    result.payload.resize(compressedSize + fixed + entryPointPath.size());

    // Compress with maximum compression level
    int compressResult = compress2(
        reinterpret_cast<Bytef*>(result.payload.data()),            // destination buffer
        &compressedSize,                                           // in/out: buffer size / actual compressed size
        reinterpret_cast<const Bytef*>(uncompressedBundle.data()), // source data
        uncompressedSize,                                          // source size
        Z_BEST_COMPRESSION                                         // compression level (9)
    );

    if (compressResult != Z_OK)
    {
        reporter.formatError("Encode failed: Compression error (zlib error %d)", compressResult);
        return std::nullopt;
    }
    result.payload.resize(compressedSize);

    // Append compressed_size field (uint64_t, 8 bytes)
    uint64_t compressedSizeField = compressedSize;
    result.payload.append(reinterpret_cast<const char*>(&compressedSizeField), sizeof(uint64_t));

    // Append uncompressed_size field (uint64_t, 8 bytes)
    uint64_t uncompressedSizeField = uncompressedSize;
    result.payload.append(reinterpret_cast<const char*>(&uncompressedSizeField), sizeof(uint64_t));

    // Append num_files field (uint32_t, 4 bytes)
    uint32_t numFiles = static_cast<uint32_t>(filePaths.size());
    result.payload.append(reinterpret_cast<const char*>(&numFiles), sizeof(uint32_t));

    // Append entry_point_path_string field (variable length)
    result.payload.append(entryPointPath);

    // Append entry_point_path_length field (uint32_t, 4 bytes)
    uint32_t entryPointPathLength = static_cast<uint32_t>(entryPointPath.size());
    result.payload.append(reinterpret_cast<const char*>(&entryPointPathLength), sizeof(uint32_t));

    // Step 4: Append the LUTE BYTE
    result.payload.append(MAGIC_FLAG, MAGIC_FLAG_SIZE);

    result.bytesWritten = result.payload.size();
    result.compressedPayloadSizeBytes = compressedSize;
    result.uncompressedPayloadSizeBytes = uncompressedSize;

    return result;
}

std::optional<LuteDecodeResult> LuteExePayload::decode(const std::string_view binary, LuteReporter& reporter)
{
    LuteDecodeResult result{reporter};
    result.payload.filePathToBytecode.clear();

    // Check minimum size for magic flag
    if (binary.size() < MAGIC_FLAG_SIZE + sizeof(uint32_t))
    {
        reporter.formatError("Decode failed: Binary too small (%zu bytes) to contain valid payload", binary.size());
        return std::nullopt;
    }

    // Check for LUTEBYTE magic flag at the end
    size_t magicOffset = binary.size() - MAGIC_FLAG_SIZE;
    if (memcmp(binary.data() + magicOffset, MAGIC_FLAG, MAGIC_FLAG_SIZE) != 0)
    {
        reporter.reportError("Decode failed: LUTEBYTE magic flag not found");
        return std::nullopt;
    }

    // Helper to read fixed-size values backwards
    auto readValue = [&binary, &reporter](size_t& pos, const char* fieldName, auto& value) -> bool
    {
        // We need this because the auto& parameter acts like a generic and we would like to strip out the & here
        using T = std::decay_t<decltype(value)>;
        if (pos < sizeof(T))
        {
            reporter.formatError("Decode failed: Incomplete %s field", fieldName);
            return false;
        }
        pos -= sizeof(T);
        memcpy(&value, binary.data() + pos, sizeof(T));
        return true;
    };

    // Helper to read variable-length bytes backwards
    auto readBytes = [&binary, &reporter](size_t& pos, size_t length, const char* fieldName) -> std::optional<std::string>
    {
        if (pos < length)
        {
            reporter.formatError("Decode failed: Incomplete %s field", fieldName);
            return std::nullopt;
        }
        pos -= length;
        return std::string(binary.data() + pos, length);
    };

    // Read metadata from LUTEBYTE back to entry_point_path_length:
    // [entry_point_path_length][entry_point_path][num_files][uncompressed_size][compressed_size][compressed_data]...[LUTEBYTE]
    size_t pos = binary.size() - MAGIC_FLAG_SIZE;

    // Read entry_point_path_length
    uint32_t entryPointPathLength;
    if (!readValue(pos, "entry_point_path_length", entryPointPathLength))
        return std::nullopt;

    // Read entry_point_path
    auto entryPointPath = readBytes(pos, entryPointPathLength, "entry_point_path");
    if (!entryPointPath)
        return std::nullopt;
    result.payload.entryPointPath = *entryPointPath;

    // Read num_files
    uint32_t numFiles;
    if (!readValue(pos, "num_files", numFiles))
        return std::nullopt;

    // Read uncompressed_size
    uint64_t uncompressedSize;
    if (!readValue(pos, "uncompressed_size", uncompressedSize))
        return std::nullopt;

    // Read compressed_size
    uint64_t compressedSize;
    if (!readValue(pos, "compressed_size", compressedSize))
        return std::nullopt;

    // Read compressed data
    if (pos < compressedSize)
    {
        reporter.formatError("Decode failed: Incomplete compressed data (expected %llu bytes)", static_cast<unsigned long long>(compressedSize));
        return std::nullopt;
    }
    pos -= compressedSize;

    // Decompress the bundle
    std::vector<Bytef> uncompressedData(uncompressedSize);
    uLongf actualUncompressedSize = uncompressedSize;
    int zlibResult =
        uncompress(uncompressedData.data(), &actualUncompressedSize, reinterpret_cast<const Bytef*>(binary.data() + pos), compressedSize);

    if (zlibResult != Z_OK)
    {
        reporter.formatError("Decode failed: Decompression error (zlib error %d)", zlibResult);
        return std::nullopt;
    }

    // Parse the decompressed bundle
    std::string_view decompressedBundle(reinterpret_cast<const char*>(uncompressedData.data()), actualUncompressedSize);
    if (!result.payload.parseFromDecompressedBundle(decompressedBundle))
    {
        reporter.reportError("Decode failed: Failed to parse decompressed bundle");
        return std::nullopt;
    }

    // Validate that the number of parsed files matches the metadata
    if (result.payload.filePathToBytecode.size() != numFiles)
    {
        reporter.formatError("Decode failed: Expected %u files but parsed %zu", numFiles, result.payload.filePathToBytecode.size());
        return std::nullopt;
    }

    // Populate result metrics
    result.bytesRead = binary.size();
    result.compressedPayloadSizeBytes = compressedSize;
    result.uncompressedPayloadSizeBytes = actualUncompressedSize;
    return result;
}

bool LuteExePayload::parseFromDecompressedBundle(std::string_view decompressedBundle)
{
    size_t offset = 0;
    filePathToBytecode.clear();
    luauConfigFiles.clear();

    // Step 1: Read num_config_entries
    if (offset + sizeof(uint32_t) > decompressedBundle.size())
    {
        reporter.reportError("Invalid bundle: incomplete num_config_entries field");
        return false;
    }

    uint32_t numConfigEntries;
    memcpy(&numConfigEntries, decompressedBundle.data() + offset, sizeof(uint32_t));
    offset += sizeof(uint32_t);

    // Step 2: Read each config entry
    for (uint32_t i = 0; i < numConfigEntries; ++i)
    {
        // Read path length
        if (offset + sizeof(uint32_t) > decompressedBundle.size())
        {
            reporter.reportError("Invalid bundle: incomplete config path length field");
            return false;
        }

        uint32_t pathLength;
        memcpy(&pathLength, decompressedBundle.data() + offset, sizeof(uint32_t));
        offset += sizeof(uint32_t);

        // Read path string
        if (offset + pathLength > decompressedBundle.size())
        {
            reporter.reportError("Invalid bundle: incomplete config path string");
            return false;
        }

        std::string configPath(decompressedBundle.data() + offset, pathLength);
        offset += pathLength;

        // Read luaurc length
        if (offset + sizeof(uint32_t) > decompressedBundle.size())
        {
            reporter.reportError("Invalid bundle: incomplete luaurc length field");
            return false;
        }

        uint32_t luaurcLength;
        memcpy(&luaurcLength, decompressedBundle.data() + offset, sizeof(uint32_t));
        offset += sizeof(uint32_t);

        // Read luaurc content
        if (offset + luaurcLength > decompressedBundle.size())
        {
            reporter.reportError("Invalid bundle: incomplete luaurc content");
            return false;
        }

        std::string luaurcContent(decompressedBundle.data() + offset, luaurcLength);
        offset += luaurcLength;

        // Store in map
        luauConfigFiles[configPath] = std::move(luaurcContent);
    }

    // Step 3: Read bytecode compiled scripts
    while (offset < decompressedBundle.size())
    {
        // Read path length
        if (offset + sizeof(uint32_t) > decompressedBundle.size())
        {
            reporter.reportError("Invalid bundle: incomplete path length field");
            return false;
        }

        uint32_t pathLength;
        memcpy(&pathLength, decompressedBundle.data() + offset, sizeof(uint32_t));
        offset += sizeof(uint32_t);

        // Read path string
        if (offset + pathLength > decompressedBundle.size())
        {
            reporter.reportError("Invalid bundle: incomplete path string");
            return false;
        }

        std::string filePath(decompressedBundle.data() + offset, pathLength);
        offset += pathLength;

        // Read bytecode size
        if (offset + sizeof(uint64_t) > decompressedBundle.size())
        {
            reporter.reportError("Invalid bundle: incomplete bytecode size field");
            return false;
        }

        uint64_t bytecodeSize;
        memcpy(&bytecodeSize, decompressedBundle.data() + offset, sizeof(uint64_t));
        offset += sizeof(uint64_t);

        // Read bytecode
        if (offset + bytecodeSize > decompressedBundle.size())
        {
            reporter.reportError("Invalid bundle: incomplete bytecode data");
            return false;
        }

        std::string bytecode(decompressedBundle.data() + offset, bytecodeSize);
        offset += bytecodeSize;

        // Store in map
        filePathToBytecode[filePath] = std::move(bytecode);
    }

    return true;
}

LuteDecodeResult::LuteDecodeResult(LuteReporter& reporter)
    : payload(reporter)
{
}

LuteExecutable::LuteExecutable(const std::string& luteRuntimePath, LuteReporter& reporter)
    : executablePath(luteRuntimePath)
    , reporter(reporter)
{
}

bool LuteExecutable::create(const std::string& outputPath, LuteExePayload& payload)
{
    auto encoded = payload.encode();
    if (!encoded)
    {
        reporter.reportError("Error: Failed to encode payload");
        return false;
    }

    return create(outputPath, *encoded);
}

bool LuteExecutable::create(const std::string& outputPath, const LuteEncodeResult& encoded)
{
#ifdef __APPLE__
    // Copy bytes only. Copying permissions from a read-only installation
    // would prevent appending the payload to an otherwise writable output.
    using File = std::unique_ptr<FILE, decltype(&fclose)>;
    File host(fopen(executablePath.c_str(), "rb"), fclose);
    if (!host)
    {
        reporter.formatError("Error: Failed to read executable '%s'", executablePath.c_str());
        return false;
    }

    // Append mode creates a new file without truncating an existing one.
    // Check the open descriptors before replacing any bytes.
    File output(fopen(outputPath.c_str(), "ab"), fclose);
    struct stat src{}, dst{};
    if (!output || fstat(fileno(host.get()), &src) || fstat(fileno(output.get()), &dst) || !S_ISREG(dst.st_mode) ||
        (src.st_dev == dst.st_dev && src.st_ino == dst.st_ino))
    {
        reporter.formatError("Error: Failed to create output file '%s'", outputPath.c_str());
        return false;
    }

    int fd = fileno(output.get());
    if (ftruncate(fd, 0) || fcopyfile(fileno(host.get()), fd, nullptr, COPYFILE_DATA) ||
        fwrite(encoded.payload.data(), 1, encoded.payload.size(), output.get()) != encoded.payload.size() ||
        fflush(output.get()) || fchmod(fd, S_IRWXU | S_IRGRP | S_IXGRP | S_IROTH | S_IXOTH))
    {
        reporter.formatError("Error: Failed to write output file '%s'", outputPath.c_str());
        return false;
    }

    if (fclose(output.release()) != 0)
    {
        reporter.formatError("Error: Failed to write output file '%s'", outputPath.c_str());
        return false;
    }
    return true;
#else
    // Stream directly from the host executable. Never open the same file
    // for truncation, even when named through a hard link or symlink.
    std::ifstream sourceExe(executablePath, std::ios::binary);
    if (!sourceExe)
    {
        reporter.formatError("Error: Failed to read executable '%s'", executablePath.c_str());
        return false;
    }

    std::error_code ec;
    if ((std::filesystem::exists(outputPath, ec) && std::filesystem::equivalent(executablePath, outputPath, ec)) || ec)
    {
        reporter.formatError("Error: Failed to create output file '%s'", outputPath.c_str());
        return false;
    }

    std::ofstream outputFile(outputPath, std::ios::binary);
    if (!outputFile)
    {
        reporter.formatError("Error: Failed to create output file '%s'", outputPath.c_str());
        return false;
    }

    char buffer[64 * 1024];
    while (sourceExe.read(buffer, sizeof(buffer)) || sourceExe.gcount() > 0)
    {
        if (!outputFile.write(buffer, sourceExe.gcount()))
            break;
    }

    if (!sourceExe.eof() || sourceExe.bad() || !outputFile.write(encoded.payload.data(), encoded.payload.size()))
    {
        reporter.formatError("Error: Failed to write output file '%s'", outputPath.c_str());
        return false;
    }
    outputFile.close();
    if (!outputFile)
    {
        reporter.formatError("Error: Failed to write output file '%s'", outputPath.c_str());
        return false;
    }

    // Set executable permissions (using libuv's permission constants)
#ifndef _WIN32
    chmod(outputPath.c_str(), S_IRWXU | S_IRGRP | S_IXGRP | S_IROTH | S_IXOTH);
#endif

    return true;
#endif
}

// The footer stores the path length after the path and the compressed
// length just before the other fixed fields. Bound both against the file
// before subtracting. On a malformed footer, preserve decode's diagnostics.
static std::streamoff payloadOffset(std::ifstream& input, std::streamoff size)
{
    constexpr std::streamoff fixedSize = MAGIC_FLAG_SIZE + 2 * sizeof(uint32_t) + 2 * sizeof(uint64_t);
    if (size < fixedSize)
        return 0;

    uint32_t pathLength;
    input.seekg(size - std::streamoff(MAGIC_FLAG_SIZE + sizeof(pathLength)));
    if (!input.read(reinterpret_cast<char*>(&pathLength), sizeof(pathLength)) || pathLength > size - fixedSize)
        return 0;

    std::streamoff metadata = size - fixedSize - pathLength;
    uint64_t compressedSize;
    input.seekg(metadata);
    if (!input.read(reinterpret_cast<char*>(&compressedSize), sizeof(compressedSize)) || compressedSize > uint64_t(metadata))
        return 0;

    return metadata - std::streamoff(compressedSize);
}

std::optional<LuteExePayload> LuteExecutable::extract()
{
    if (isDirectory(executablePath))
        return std::nullopt;

    std::ifstream exeFile(executablePath, std::ios::binary | std::ios::ate);

    if (!exeFile)
        return std::nullopt;

    // Get file size
    std::streampos fileSize = exeFile.tellg();
    if (fileSize < 0)
        return std::nullopt;

    // Early check: validate LUTEBYTE magic flag at end before reading entire file
    if (fileSize < static_cast<std::streampos>(MAGIC_FLAG_SIZE))
        return std::nullopt;

    exeFile.seekg(-static_cast<std::streamoff>(MAGIC_FLAG_SIZE), std::ios::end);
    char magicBuffer[MAGIC_FLAG_SIZE];
    if (!exeFile.read(magicBuffer, MAGIC_FLAG_SIZE))
        return std::nullopt;

    if (memcmp(magicBuffer, MAGIC_FLAG, MAGIC_FLAG_SIZE) != 0)
        return std::nullopt;

    std::streamoff offset = payloadOffset(exeFile, fileSize);
    std::streamoff length = std::streamoff(fileSize) - offset;
    if (!exeFile || uint64_t(length) > SIZE_MAX)
        return std::nullopt;

    exeFile.seekg(offset);
    std::vector<char> fileData(static_cast<size_t>(length));
    if (!exeFile.read(fileData.data(), length))
        return std::nullopt;

    // Decode the payload
    std::optional<LuteDecodeResult> decodedPayload = LuteExePayload::decode(std::string_view(fileData.data(), fileData.size()), reporter);
    if (!decodedPayload)
        return std::nullopt;

    return std::move(decodedPayload->payload);
}
