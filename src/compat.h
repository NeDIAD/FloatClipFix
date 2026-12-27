#pragma once

#include <link.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace compat {
struct Profile {
    const char* name;
    const char* engine;
    const char* server;
};

inline constexpr Profile profiles[] = {
    {"legacy-2018", "ea560bf3865203fe94db9ca1ed887616f657fc95", "14c35ff8dc6935a883b5ef31d8d88b347f5bff48"},
    {"legacy-2023", "95e103de0d20a070ffb3c0340e7e8397feca360d", "1db8361a2cad3f6ff19aaa54a453b16f1cd1351e"},
};

inline const Profile* lookup(const char* engine, const char* server) {
    for (const auto& p : profiles)
        if (!strcmp(engine, p.engine) && !strcmp(server, p.server)) return &p;

    return nullptr;
}

struct Owner {
    uintptr_t address;
    char id[41] = "unavailable";
};

inline bool readable(const dl_phdr_info& info, const Elf32_Phdr& note) {
    for (unsigned i = 0; i < info.dlpi_phnum; ++i) {
        const auto& load = info.dlpi_phdr[i];
        if (load.p_type != PT_LOAD || !(load.p_flags & PF_R) || note.p_vaddr < load.p_vaddr)
            continue;

        const auto offset = note.p_vaddr - load.p_vaddr;
        if (offset <= load.p_memsz && note.p_filesz <= load.p_memsz - offset) return true;
    }

    return false;
}

inline int findOwner(dl_phdr_info* info, size_t, void* ctx) {
    auto& owner = *static_cast<Owner*>(ctx);
    bool contains = false;
    for (unsigned i = 0; i < info->dlpi_phnum; ++i) {
        const auto& ph = info->dlpi_phdr[i];
        const uintptr_t base = info->dlpi_addr + ph.p_vaddr;

        if (ph.p_type == PT_LOAD && owner.address >= base &&
            owner.address - base < ph.p_memsz) contains = true;
    }

    if (!contains) return 0;
    for (unsigned i = 0; i < info->dlpi_phnum; ++i) {
        const auto& ph = info->dlpi_phdr[i];
        if (ph.p_type != PT_NOTE || !readable(*info, ph)) continue;

        auto* data = reinterpret_cast<const unsigned char*>(info->dlpi_addr + ph.p_vaddr);
        size_t remaining = ph.p_filesz;

        while (remaining >= sizeof(Elf32_Nhdr)) {
            Elf32_Nhdr h;
            memcpy(&h, data, sizeof h);
            remaining -= sizeof h;
            data += sizeof h;

            const uint64_t names = (uint64_t(h.n_namesz) + 3) & ~uint64_t(3);
            const uint64_t desc = (uint64_t(h.n_descsz) + 3) & ~uint64_t(3);

            if (names + desc > remaining) break;
            if (h.n_type == NT_GNU_BUILD_ID && h.n_namesz == 4 && h.n_descsz == 20 &&
                !memcmp(data, "GNU", 4)) {
                for (unsigned j = 0; j < 20; ++j)
                    snprintf(owner.id + j * 2, 3, "%02x", data[names + j]);
                return 1;
            }

            remaining -= names + desc;
            data += names + desc;
        }
    }
    return 1;
}

inline Owner identify(const void* object) {
    Owner owner{};

    if (!object) return owner;
    memcpy(&owner.address, object, sizeof owner.address);
    dl_iterate_phdr(findOwner, &owner);

    return owner;
}
} // namespace compat
