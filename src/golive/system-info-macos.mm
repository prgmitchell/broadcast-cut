#include "system-info.hpp"

#import <Foundation/Foundation.h>
#include <cstring>
#include <util/platform.h>
#include <sys/sysctl.h>

static std::optional<std::string> cpu_name()
{
    size_t size = 0;
    if (sysctlbyname("machdep.cpu.brand_string", nullptr, &size, nullptr, 0) != 0 || !size)
        return std::nullopt;
    std::string name(size, '\0');
    if (sysctlbyname("machdep.cpu.brand_string", name.data(), &size, nullptr, 0) != 0)
        return std::nullopt;
    name.resize(strnlen(name.c_str(), size));
    return name;
}

void system_info(GoLiveApi::Capabilities &capabilities)
{
    NSProcessInfo *process = [NSProcessInfo processInfo];
    const NSOperatingSystemVersion version = process.operatingSystemVersion;
    auto &system = capabilities.system;
    system.name = "macOS";
    system.version = process.operatingSystemVersionString.UTF8String;
    system.release = std::to_string(version.majorVersion) + "." + std::to_string(version.minorVersion);
    system.bits = sizeof(void *) * 8;
    system.armEmulation = os_get_emulation_status();
    capabilities.cpu.name = cpu_name();
    capabilities.cpu.physical_cores = os_get_physical_cores();
    capabilities.cpu.logical_cores = os_get_logical_cores();
    capabilities.memory.total = os_get_sys_total_size();
    capabilities.memory.free = os_get_sys_free_size();
#ifdef __aarch64__
    system.arm = true;
    GoLiveApi::Gpu gpu {};
    gpu.vendor_id = 0x106b;
    gpu.model = capabilities.cpu.name.value_or("Apple GPU");
    obs_enter_graphics();
    if (const char *driver = gs_get_driver_version())
        gpu.driver_version = driver;
    obs_leave_graphics();
    capabilities.gpu = std::vector<GoLiveApi::Gpu> {std::move(gpu)};
#else
    system.arm = system.armEmulation;
#endif
}
