/** Byte-for-byte compatibility fixtures for every supported header layout. */

#include <catch2/catch_test_macros.hpp>

#include "support/prof_fixture.h"
#include "support/prof_image.h"

#include <easy/profiler.h>
#include <easy/writer.h>

#include <cctype>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

int hexDigit(char value)
{
    if (value >= '0' && value <= '9')
        return value - '0';
    if (value >= 'a' && value <= 'f')
        return value - 'a' + 10;
    if (value >= 'A' && value <= 'F')
        return value - 'A' + 10;
    return -1;
}

std::vector<char> loadHexFixture(const char* name)
{
    const std::string path = std::string(EASY_TEST_SOURCE_DIR) + "/golden/" + name;
    std::ifstream input(path.c_str());
    REQUIRE(input.good());

    std::vector<char> bytes;
    int high = -1;
    char value = 0;
    while (input.get(value))
    {
        if (std::isspace(static_cast<unsigned char>(value)))
            continue;
        const int digit = hexDigit(value);
        REQUIRE(digit >= 0);
        if (high < 0)
            high = digit;
        else
        {
            bytes.push_back(static_cast<char>((high << 4) | digit));
            high = -1;
        }
    }
    REQUIRE(high < 0);
    return bytes;
}

void checkGolden(const char* filename, uint32_t expectedVersion)
{
    const std::vector<char> bytes = loadHexFixture(filename);
    easy_test::TempFile file("golden_profile");
    easy_test::writeBytes(bytes, file.path());

    easy_test::LoadedProfile profile;
    easy_test::loadProfile(file.path(), profile);

    INFO("fixture: " << filename << ", reader log: " << profile.readerLog);
    REQUIRE(profile.readerLog.empty());
    REQUIRE(profile.version == expectedVersion);
    REQUIRE(profile.blocksRead == 1);
    REQUIRE(profile.threadedTrees.size() == 1);
    REQUIRE(profile.threadedTrees.begin()->second.thread_name == "main");
    REQUIRE(easy_test::findDescriptor(profile, profiler::BlockType::Block, "root") != nullptr);
    REQUIRE(easy_test::findBlockIndex(profile, "root") >= 0);
}

void resave(const easy_test::LoadedProfile& profile, const easy_test::TempFile& output)
{
    std::stringstream log;
    const profiler::blocks_t& blocks = profile.blocks;
    const profiler::block_index_t written = writeTreesToFile(
        output.c_str(), profile.serializedDescriptors, profile.descriptors, profile.descriptorsCount,
        profile.threadedTrees, profile.bookmarks,
        [&blocks](profiler::block_index_t index) -> const profiler::BlocksTree& { return blocks[index]; },
        profile.beginEndTime.beginTime, profile.beginEndTime.endTime, profile.pid, log);
    INFO("writer log: " << log.str());
    REQUIRE(written == profile.blocksRead);
}

} // namespace

TEST_CASE("Golden profiles preserve every supported wire layout", "[golden][format][legacy]")
{
    checkGolden("v1_3.prof.hex", easy_test::makeVersion(1, 3, 0));
    checkGolden("v2_0.prof.hex", easy_test::makeVersion(2, 0, 0));
    checkGolden("v2_1.prof.hex", profiler::formatVersion());
}

TEST_CASE("A 1.2 context switch keeps its target and name after a re-save", "[golden][legacy][cswitch]")
{
    for (const std::string name : {"sh", "worker"})
    {
        CAPTURE(name);
        const std::string fixture = "v1_2_" + name + ".prof.hex";
        easy_test::TempFile original("golden_v12_switch"), saved("golden_v12_switch_saved");
        easy_test::writeBytes(loadHexFixture(fixture.c_str()), original.path());
        const auto check = [&name](const easy_test::LoadedProfile& profile) {
            INFO("reader log: " << profile.readerLog);
            REQUIRE(profile.readerLog.empty());
            REQUIRE(profile.blocksRead == 2);
            REQUIRE(profile.threadedTrees.size() == 1);
            const auto& root = profile.threadedTrees.begin()->second;
            REQUIRE(root.thread_name == "main");
            REQUIRE(root.sync.size() == 1);
            const auto* cs = profile.blocks.at(root.sync.front()).cs;
            REQUIRE(cs->tid() == 7);
            REQUIRE(cs->name() == name);
            REQUIRE(root.children.size() == 1);
            REQUIRE(std::string(easy_test::blockName(profile, root.children.front())) == "legacy-root");
        };

        easy_test::LoadedProfile profile, reloaded;
        easy_test::loadProfile(original.path(), profile, true);
        check(profile);
        REQUIRE(profile.version == easy_test::makeVersion(1, 2, 0));
        resave(profile, saved);
        easy_test::loadProfile(saved.path(), reloaded, true);
        check(reloaded);
        REQUIRE(reloaded.version == profiler::formatVersion());
    }
}

TEST_CASE("A 1.2 switch needs a terminator and room for the wider ID", "[golden][legacy][cswitch]")
{
    const auto original = loadHexFixture("v1_2_sh.prof.hex");
    // This fixture stores the payload sum at 40, a 23-byte switch at 120
    // and a 21-byte regular block immediately after the switch section.
    const size_t prefix = 118;
    const size_t name = prefix + sizeof(uint16_t) + 20;
    REQUIRE(original.at(prefix) == 23);
    REQUIRE(original.at(name + 2) == '\0');
    const uint16_t sizes[] = {20, 21, 65531, 65532};
    for (uint16_t size : sizes)
    {
        CAPTURE(size);
        auto bytes = original;
        bytes.erase(bytes.begin() + name, bytes.begin() + name + 3);
        bytes.insert(bytes.begin() + name, size - 20, 'x');
        if (size > 20)
            bytes[name + size - 21] = '\0';
        const uint64_t total = size + 21U;
        std::memcpy(bytes.data() + 40, &total, sizeof(total));
        std::memcpy(bytes.data() + prefix, &size, sizeof(size));

        easy_test::TempFile file("golden_v12_bounds");
        easy_test::writeBytes(bytes, file.path());
        easy_test::LoadedProfile profile;
        easy_test::loadProfile(file.path(), profile);
        const bool valid = size == 21 || size == 65531;
        REQUIRE(profile.blocksRead == (valid ? 2 : 0));
        REQUIRE(profile.readerLog.empty() == valid);
    }
}

TEST_CASE("A 2.1 string above the current capture limit survives a re-save", "[golden][legacy][values]")
{
    easy_test::TempFile original("golden_v21_string");
    easy_test::writeBytes(loadHexFixture("v2_1_long_string.prof.hex"), original.path());
    easy_test::TempFile saved("golden_v21_string_saved");
    const auto check = [](const easy_test::LoadedProfile& profile) {
        INFO("reader log: " << profile.readerLog);
        REQUIRE(profile.readerLog.empty());
        REQUIRE(profile.version == easy_test::makeVersion(2, 1, 0));
        REQUIRE(profile.blocksRead == 2);
        const auto* value = easy_test::findValue(profile, "actual");
        REQUIRE(value != nullptr);
        REQUIRE(value->type() == profiler::DataType::String);
        REQUIRE(value->data_size() == 2822);
        REQUIRE(std::string(value->data(), value->data_size()) == std::string(2822, 'x'));
    };

    easy_test::LoadedProfile profile, reloaded;
    easy_test::loadProfile(original.path(), profile);
    check(profile);
    resave(profile, saved);
    easy_test::loadProfile(saved.path(), reloaded);
    check(reloaded);
}

TEST_CASE("A profile written by the real 2.1 writer still opens", "[golden][format][legacy]")
{
    // This fixture was produced by building easy_profiler
    // v2.1.0 and running its writeTreesToStream() - the path behind the GUI's
    // "Save As". That writer declared descriptors_memory_size as the descriptor
    // payload sum PLUS the two-byte record prefixes, so a reader that demands
    // the payload sum exactly rejects every trace a 2.x GUI ever saved.
    //
    // Fixtures synthesized from a current dump cannot catch that: they carry
    // whatever the current writer emits. This one is a real artifact.
    const std::vector<char> bytes = loadHexFixture("v2_1_writer.prof.hex");

    easy_test::ProfImage image;
    easy_test::TempFile file("golden_v21_writer");
    easy_test::writeBytes(bytes, file.path());
    REQUIRE(image.loadFrom(file.path()));

    // Pin the property that makes this fixture worth keeping. If someone
    // regenerates it with a current build, this fails instead of silently
    // turning the test into a duplicate of the v2_1 case above.
    size_t offset = easy_test::ProfHeader::Size;
    uint64_t payloadSum = 0;
    for (uint32_t i = 0; i < image.totalDescriptors(); ++i)
    {
        const uint16_t size = image.read<uint16_t>(offset);
        payloadSum += size;
        offset += sizeof(uint16_t) + size;
    }
    REQUIRE(image.descriptorsMemorySize() ==
            payloadSum + static_cast<uint64_t>(image.totalDescriptors()) * sizeof(uint16_t));
    REQUIRE(image.descriptorsMemorySize() != payloadSum);

    easy_test::LoadedProfile profile;
    easy_test::loadProfile(file.path(), profile);

    INFO("reader log: " << profile.readerLog);
    REQUIRE(profile.readerLog.empty());
    REQUIRE(profile.version == easy_test::makeVersion(2, 1, 0));
    REQUIRE(profile.blocksRead == 1);
    REQUIRE(easy_test::findDescriptor(profile, profiler::BlockType::Block, "root") != nullptr);
    REQUIRE(easy_test::findBlockIndex(profile, "root") >= 0);
}

TEST_CASE("A profile re-saved six times by the 2.1 writer still opens", "[golden][format][legacy]")
{
    // The 2.1 reader allocated the declared descriptor size and the 2.1 writer
    // then declared that allocation plus the prefixes again, so every
    // load/save cycle through a 2.x GUI compounds the surplus. This file - 17
    // descriptors, one block, six cycles - declares 12 * descriptors_count
    // bytes the descriptor section does not hold, which with so small a block
    // section is more than the record prefixes and thread header could cover.
    const std::vector<char> bytes = loadHexFixture("v2_1_writer_resaved.prof.hex");

    easy_test::ProfImage image;
    easy_test::TempFile file("golden_v21_writer_resaved");
    easy_test::writeBytes(bytes, file.path());
    REQUIRE(image.loadFrom(file.path()));

    size_t offset = easy_test::ProfHeader::Size;
    uint64_t payloadSum = 0;
    for (uint32_t i = 0; i < image.totalDescriptors(); ++i)
    {
        const uint16_t size = image.read<uint16_t>(offset);
        payloadSum += size;
        offset += sizeof(uint16_t) + size;
    }
    REQUIRE(image.totalDescriptors() == 17);
    REQUIRE(image.totalBlocks() == 1);
    REQUIRE(image.descriptorsMemorySize() ==
            payloadSum + 6 * static_cast<uint64_t>(image.totalDescriptors()) * sizeof(uint16_t));

    easy_test::LoadedProfile profile;
    easy_test::loadProfile(file.path(), profile);

    INFO("reader log: " << profile.readerLog);
    REQUIRE(profile.readerLog.empty());
    REQUIRE(profile.version == easy_test::makeVersion(2, 1, 0));
    REQUIRE(profile.blocksRead == 1);
    REQUIRE(profile.descriptorsCount == 17);
    REQUIRE(easy_test::findBlockIndex(profile, "the_only_block") >= 0);

    // The current writer re-saves what was read, declares the payload sum and
    // reads its own output back.
    easy_test::TempFile resaved("golden_v21_writer_resaved_again");
    resave(profile, resaved);

    easy_test::ProfImage resavedImage;
    REQUIRE(resavedImage.loadFrom(resaved.path()));
    REQUIRE(resavedImage.descriptorsMemorySize() == payloadSum);

    easy_test::LoadedProfile reloaded;
    easy_test::loadProfile(resaved.path(), reloaded);
    INFO("reader log: " << reloaded.readerLog);
    REQUIRE(reloaded.readerLog.empty());
    REQUIRE(reloaded.blocksRead == 1);
    REQUIRE(easy_test::findBlockIndex(reloaded, "the_only_block") >= 0);
}
