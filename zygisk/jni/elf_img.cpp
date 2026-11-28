#include "elf_img.h"

#include <android/log.h>
#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "easyspoof-elfimg", __VA_ARGS__)

namespace {
// Find the runtime load base (mapping with file offset 0) and full path of the
// library whose mapped path ends with /<name>.
bool find_module(std::string_view name, uintptr_t &base, std::string &path) {
    FILE *f = fopen("/proc/self/maps", "re");
    if (!f) return false;
    char line[1024];
    std::string want = "/";
    want += std::string(name);
    bool found = false;
    while (fgets(line, sizeof(line), f)) {
        uintptr_t start;
        unsigned long off;
        char perms[5] = {0}, p[700] = {0};
        // start-end perms offset dev inode path
        if (sscanf(line, "%lx-%*lx %4s %lx %*x:%*x %*lu %699s", &start, perms, &off, p) < 4)
            continue;
        std::string_view sp(p);
        if (sp.size() < want.size()) continue;
        if (sp.compare(sp.size() - want.size(), want.size(), want) != 0) continue;
        if (off != 0) continue;  // want the first segment (file offset 0)
        base = start;
        path = p;
        found = true;
        break;
    }
    fclose(f);
    return found;
}
}  // namespace

ElfImg::ElfImg(std::string_view name) {
    uintptr_t load_base = 0;
    if (!find_module(name, load_base, path_)) {
        LOG("module %.*s not found in maps", (int) name.size(), name.data());
        return;
    }
    int fd = open(path_.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) { LOG("open %s failed", path_.c_str()); return; }
    struct stat st{};
    if (fstat(fd, &st) != 0) { close(fd); return; }
    size_ = st.st_size;
    map_ = mmap(nullptr, size_, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map_ == MAP_FAILED) { map_ = nullptr; LOG("mmap %s failed", path_.c_str()); return; }

    auto *base8 = static_cast<uint8_t *>(map_);
    auto *ehdr = reinterpret_cast<Elf64_Ehdr *>(base8);
    if (memcmp(ehdr->e_ident, ELFMAG, SELFMAG) != 0) { LOG("bad elf magic"); return; }

    // Load bias: load_base corresponds to the first PT_LOAD (offset 0). Its
    // p_vaddr (aligned down to page) is the link-time address of load_base.
    auto *phdr = reinterpret_cast<Elf64_Phdr *>(base8 + ehdr->e_phoff);
    uintptr_t first_load_vaddr = 0;
    for (int i = 0; i < ehdr->e_phnum; ++i) {
        if (phdr[i].p_type == PT_LOAD) {
            first_load_vaddr = phdr[i].p_vaddr - (phdr[i].p_vaddr % phdr[i].p_align);
            break;
        }
    }
    bias_ = load_base - first_load_vaddr;

    // Walk section headers; index both .dynsym and .symtab.
    auto *shdr = reinterpret_cast<Elf64_Shdr *>(base8 + ehdr->e_shoff);
    for (int i = 0; i < ehdr->e_shnum; ++i) {
        if (shdr[i].sh_type != SHT_SYMTAB && shdr[i].sh_type != SHT_DYNSYM) continue;
        auto *syms = reinterpret_cast<Elf64_Sym *>(base8 + shdr[i].sh_offset);
        size_t count = shdr[i].sh_entsize ? shdr[i].sh_size / shdr[i].sh_entsize : 0;
        const char *strtab = reinterpret_cast<const char *>(base8 + shdr[shdr[i].sh_link].sh_offset);
        for (size_t s = 0; s < count; ++s) {
            if (syms[s].st_name == 0 || syms[s].st_value == 0) continue;
            const char *nm = strtab + syms[s].st_name;
            syms_.emplace(nm, syms[s].st_value);  // keep first (dynsym walked too)
        }
    }
    LOG("%s: base=%p bias=%p symbols=%zu", path_.c_str(), (void *) load_base, (void *) bias_,
        syms_.size());
}

ElfImg::~ElfImg() {
    if (map_) munmap(map_, size_);
}

void *ElfImg::getSymbAddress(std::string_view name) const {
    auto it = syms_.find(std::string(name));
    if (it == syms_.end()) return nullptr;
    return reinterpret_cast<void *>(bias_ + it->second);
}
