/*
 * Pure C++17 (-fno-exceptions -fno-rtti) bridge exposing LLVM's in-process
 * archive writer, COFF .def -> import library generator, and embedded LLD
 * linker behind ae_ir's pure C17 API.
 */
extern "C" {
#include <ae/ir/ir.h>
}

#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <llvm/ADT/ArrayRef.h>
#include <llvm/ADT/SmallVector.h>
#include <llvm/BinaryFormat/COFF.h>
#include <llvm/MC/MCSubtargetInfo.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Object/Archive.h>
#include <llvm/Object/ArchiveWriter.h>
#include <llvm/Object/COFFImportFile.h>
#include <llvm/Object/COFFModuleDefinition.h>
#include <llvm/Support/Error.h>
#include <llvm/Support/MemoryBuffer.h>
#include <llvm/Support/Parallel.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/Threading.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/TargetParser/Triple.h>

#ifdef AE_IR_HAS_EMBEDDED_LLD
#include <lld/Common/Driver.h>

LLD_HAS_DRIVER(coff)
LLD_HAS_DRIVER(elf)
LLD_HAS_DRIVER(mingw)
LLD_HAS_DRIVER(macho)
#endif

static void write_err(char *err_buf, size_t err_cap, const std::string &msg) {
    if (err_buf == nullptr || err_cap == 0u) return;
    size_t n = msg.size();
    if (n >= err_cap) n = err_cap - 1u;
    if (n > 0u) std::memcpy(err_buf, msg.data(), n);
    err_buf[n] = '\0';
}

extern "C" bool ae_ir_has_embedded_archive(void) {
    return true;
}

extern "C" bool ae_ir_has_embedded_lld(void) {
#ifdef AE_IR_HAS_EMBEDDED_LLD
    return true;
#else
    return false;
#endif
}

extern "C" bool ir_llvm_is_cpu_valid(const char *triple, const char *cpu) {
    if (triple == nullptr || cpu == nullptr || cpu[0] == '\0') return false;
    llvm::Triple tt(triple);
    std::string err;
    const llvm::Target *target = llvm::TargetRegistry::lookupTarget(tt, err);
    if (target == nullptr) return false;
    std::unique_ptr<llvm::MCSubtargetInfo> sti(target->createMCSubtargetInfo(tt, "", ""));
    if (!sti) return false;
    return sti->isCPUStringValid(cpu);
}

extern "C" bool ir_llvm_has_feature(const char *triple, const char *cpu, const char *features, const char *feature) {
    if (triple == nullptr || feature == nullptr || feature[0] == '\0') return false;
    llvm::Triple tt(triple);
    std::string err;
    const llvm::Target *target = llvm::TargetRegistry::lookupTarget(tt, err);
    if (target == nullptr) return false;
    std::unique_ptr<llvm::MCSubtargetInfo> sti(
        target->createMCSubtargetInfo(tt, cpu != nullptr ? cpu : "", features != nullptr ? features : "")
    );
    if (!sti) return false;
    return sti->checkFeatures(std::string("+") + feature);
}

extern "C" uint64_t ir_llvm_query_feature_mask(
    const char *triple,
    const char *cpu,
    const char *features,
    SemanticArch arch
) {
    uint64_t mask = 0ull;
    if (arch == SEMANTIC_ARCH_AARCH64) {
        mask |= (uint64_t)SEMANTIC_FEATURE_NEON | (uint64_t)SEMANTIC_FEATURE_FMA;
    }
    if (triple == nullptr) return mask;
    llvm::Triple tt(triple);
    std::string err;
    const llvm::Target *target = llvm::TargetRegistry::lookupTarget(tt, err);
    if (target == nullptr) return mask;
    std::unique_ptr<llvm::MCSubtargetInfo> sti(
        target->createMCSubtargetInfo(tt, cpu != nullptr ? cpu : "", features != nullptr ? features : "")
    );
    if (!sti) return mask;

    if (arch == SEMANTIC_ARCH_X86 || arch == SEMANTIC_ARCH_X86_64) {
        struct FeatEntry {
            const char *llvm_check;
            uint64_t bit;
        };
        static const FeatEntry kX86Feats[] = {
            {"+sse2",    (uint64_t)SEMANTIC_FEATURE_SSE2},
            {"+ssse3",   (uint64_t)SEMANTIC_FEATURE_SSSE3},
            {"+sse4.1",  (uint64_t)SEMANTIC_FEATURE_SSE4_1},
            {"+sse4.2",  (uint64_t)SEMANTIC_FEATURE_SSE4_2},
            {"+popcnt",  (uint64_t)SEMANTIC_FEATURE_POPCNT},
            {"+lzcnt",   (uint64_t)SEMANTIC_FEATURE_LZCNT},
            {"+bmi",     (uint64_t)SEMANTIC_FEATURE_BMI1},
            {"+bmi2",    (uint64_t)SEMANTIC_FEATURE_BMI2},
            {"+avx",     (uint64_t)SEMANTIC_FEATURE_AVX},
            {"+avx2",    (uint64_t)SEMANTIC_FEATURE_AVX2},
            {"+fma",     (uint64_t)SEMANTIC_FEATURE_FMA},
            {"+aes",     (uint64_t)SEMANTIC_FEATURE_AES},
            {"+pclmul",  (uint64_t)SEMANTIC_FEATURE_PCLMULQDQ},
            {"+avx512f", (uint64_t)SEMANTIC_FEATURE_AVX512F},
        };
        for (const FeatEntry &e : kX86Feats) {
            if (sti->checkFeatures(e.llvm_check)) {
                mask |= e.bit;
            }
        }
    } else if (arch == SEMANTIC_ARCH_AARCH64) {
        if (sti->checkFeatures("+crc")) {
            mask |= (uint64_t)SEMANTIC_FEATURE_CRC;
        }
        if (sti->checkFeatures("+aes")) {
            mask |= (uint64_t)SEMANTIC_FEATURE_AES | (uint64_t)SEMANTIC_FEATURE_PMULL;
        }
        if (sti->checkFeatures("+sha2")) {
            mask |= (uint64_t)SEMANTIC_FEATURE_SHA2;
        }
        if (sti->checkFeatures("+dotprod")) {
            mask |= (uint64_t)SEMANTIC_FEATURE_DOTPROD;
        }
    }
    return mask;
}

extern "C" bool ae_ir_write_archive(
    IrArchiveKind kind,
    const char *out_path,
    const char *const *obj_paths,
    size_t obj_count,
    char *err_buf,
    size_t err_cap
) {
    if (out_path == nullptr || (obj_count > 0u && obj_paths == nullptr)) {
        write_err(err_buf, err_cap, "invalid arguments to ae_ir_write_archive");
        return false;
    }

    std::vector<llvm::NewArchiveMember> members;
    members.reserve(obj_count);

    for (size_t i = 0; i < obj_count; ++i) {
        if (obj_paths[i] == nullptr) {
            write_err(err_buf, err_cap, "null object path in ae_ir_write_archive");
            return false;
        }
        auto member_or_err = llvm::NewArchiveMember::getFile(obj_paths[i], /*Deterministic=*/true);
        if (!member_or_err) {
            write_err(err_buf, err_cap, llvm::toString(member_or_err.takeError()));
            return false;
        }
        llvm::NewArchiveMember m = std::move(*member_or_err);
        m.MemberName = llvm::sys::path::filename(m.MemberName);
        members.push_back(std::move(m));
    }

    llvm::object::Archive::Kind ak = llvm::object::Archive::K_GNU;
    switch (kind) {
    case IR_ARCHIVE_COFF:   ak = llvm::object::Archive::K_COFF; break;
    case IR_ARCHIVE_DARWIN: ak = llvm::object::Archive::K_DARWIN; break;
    case IR_ARCHIVE_GNU:
    default:                ak = llvm::object::Archive::K_GNU; break;
    }

    llvm::Error err = llvm::writeArchive(
        out_path,
        members,
        llvm::SymtabWritingMode::NormalSymtab,
        ak,
        /*Deterministic=*/true,
        /*Thin=*/false
    );
    if (err) {
        write_err(err_buf, err_cap, llvm::toString(std::move(err)));
        return false;
    }
    return true;
}

extern "C" bool ae_ir_create_coff_import_lib(
    IrCoffMachine machine,
    bool is_mingw,
    const char *def_path,
    const char *out_lib_path,
    char *err_buf,
    size_t err_cap
) {
    if (def_path == nullptr || out_lib_path == nullptr) {
        write_err(err_buf, err_cap, "invalid arguments to ae_ir_create_coff_import_lib");
        return false;
    }

    auto mb_or_err = llvm::MemoryBuffer::getFile(def_path);
    if (!mb_or_err) {
        write_err(err_buf, err_cap, std::string("failed to read .def file: ") + mb_or_err.getError().message());
        return false;
    }

    llvm::COFF::MachineTypes mt = llvm::COFF::IMAGE_FILE_MACHINE_AMD64;
    bool add_underscores = false;
    switch (machine) {
    case IR_COFF_MACHINE_I386:
        mt = llvm::COFF::IMAGE_FILE_MACHINE_I386;
        add_underscores = true;
        break;
    case IR_COFF_MACHINE_ARM64:
        mt = llvm::COFF::IMAGE_FILE_MACHINE_ARM64;
        add_underscores = false;
        break;
    case IR_COFF_MACHINE_AMD64:
    default:
        mt = llvm::COFF::IMAGE_FILE_MACHINE_AMD64;
        add_underscores = false;
        break;
    }

    auto def_or_err = llvm::object::parseCOFFModuleDefinition(
        (*mb_or_err)->getMemBufferRef(),
        mt,
        /*MingwDef=*/is_mingw,
        /*AddUnderscores=*/add_underscores
    );
    if (!def_or_err) {
        write_err(err_buf, err_cap, llvm::toString(def_or_err.takeError()));
        return false;
    }

    llvm::object::COFFModuleDefinition def = std::move(*def_or_err);
    std::string dll_name = def.OutputFile;
    if (dll_name.empty()) {
        llvm::StringRef stem = llvm::sys::path::stem(def_path);
        dll_name = (stem + ".dll").str();
    }

    llvm::Error err = llvm::object::writeImportLibrary(
        dll_name,
        out_lib_path,
        def.Exports,
        mt,
        /*MinGW=*/is_mingw
    );
    if (err) {
        write_err(err_buf, err_cap, llvm::toString(std::move(err)));
        return false;
    }
    return true;
}

extern "C" bool ae_ir_lld_link(
    IrLldFlavor flavor,
    const char *const *argv,
    size_t argc,
    Arena *arena,
    char **out_output,
    size_t *out_output_len
) {
    if (out_output != nullptr) *out_output = nullptr;
    if (out_output_len != nullptr) *out_output_len = 0u;

#ifdef AE_IR_HAS_EMBEDDED_LLD
    const char *flavor_str = "gnu";
    switch (flavor) {
    case IR_LLD_COFF:  flavor_str = "link"; break;
    case IR_LLD_MACHO: flavor_str = "darwin"; break;
    case IR_LLD_MINGW:
    case IR_LLD_ELF:
    default:           flavor_str = "gnu"; break;
    }

    std::vector<const char *> args;
    args.reserve(argc + 3u);
    args.push_back("lld");
    args.push_back("-flavor");
    args.push_back(flavor_str);
    for (size_t i = 0; i < argc; ++i) {
        args.push_back(argv[i]);
    }

    /*
     * Clamp LLVM's global parallel strategy to <= 16 BEFORE the process-wide
     * ThreadPoolExecutor singleton is instantiated. lld::elf::link caps its
     * per-thread arrays at 16 threads, whereas lld::coff::link does not; on
     * >16-core hosts running COFF before ELF in the same process would
     * otherwise produce getThreadIndex() >= 16 inside lld::elf::link.
     */
    static std::once_flag s_parallel_init_once;
    std::call_once(s_parallel_init_once, []() {
        if (llvm::parallel::strategy.compute_thread_count() > 16u) {
            llvm::parallel::strategy = llvm::hardware_concurrency(16u);
        }
    });

    std::string out_str;
    std::string err_str;
    llvm::raw_string_ostream out_os(out_str);
    llvm::raw_string_ostream err_os(err_str);

    static const lld::DriverDef kDrivers[] = {
        {lld::WinLink, &lld::coff::link},
        {lld::Gnu, &lld::elf::link},
        {lld::MinGW, &lld::mingw::link},
        {lld::Darwin, &lld::macho::link},
    };

    lld::Result res = lld::lldMain(args, out_os, err_os, kDrivers);
    out_os.flush();
    err_os.flush();

    std::string combined = err_str;
    if (!out_str.empty()) {
        if (!combined.empty() && combined.back() != '\n') combined.push_back('\n');
        combined += out_str;
    }

    if (arena != nullptr && out_output != nullptr && !combined.empty()) {
        char *copy = ae_arena_strndup(arena, combined.data(), combined.size());
        *out_output = copy;
        if (out_output_len != nullptr) *out_output_len = combined.size();
    }
    return res.retCode == 0;
#else
    (void)flavor;
    (void)argv;
    (void)argc;
    if (arena != nullptr && out_output != nullptr) {
        const char *msg = "embedded LLD is not enabled in this build";
        size_t len = std::strlen(msg);
        *out_output = ae_arena_strndup(arena, msg, len);
        if (out_output_len != nullptr) *out_output_len = len;
    }
    return false;
#endif
}
