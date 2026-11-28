#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

// Minimal ELF64 symbol resolver. Reads BOTH .dynsym and .symtab from the
// on-disk library file (ART's internal functions LSPlant needs are only in
// .symtab, which dlsym/DobbySymbolResolver miss), and maps them to runtime
// addresses using the load bias from /proc/self/maps.
class ElfImg {
public:
    explicit ElfImg(std::string_view name);
    ~ElfImg();
    void *getSymbAddress(std::string_view name) const;
    bool valid() const { return bias_ != 0; }

private:
    std::string path_;
    uintptr_t bias_ = 0;          // runtime_addr = bias_ + st_value
    void *map_ = nullptr;
    size_t size_ = 0;
    std::unordered_map<std::string, uintptr_t> syms_;
};
