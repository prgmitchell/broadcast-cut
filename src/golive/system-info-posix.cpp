#include "system-info.hpp"
#include "util/dstr.hpp"
#include "util/platform.h"
#include <sys/utsname.h>
#include <unistd.h>
#include <string>
#include <fstream>
#include <regex>

using namespace std;

extern "C" {
#include "pci/pci.h"
}

namespace {
struct drm_card_info {
	uint16_t vendor_id;
	uint16_t device_id;
	uint16_t subsystem_vendor;
	uint16_t subsystem_device;

	uint16_t match_count;

	uint64_t dedicated_vram_total;
	uint64_t shared_system_memory_total;

	std::string dbsf;
	std::string device_name;
	std::string vendor_name;
};

constexpr std::string_view WHITE_SPACE = " \f\n\r\t\v";

void trim_ws(std::string &s)
{

	size_t pos = s.find_first_not_of(WHITE_SPACE);
	if (pos != std::string::npos) {
		s = s.substr(pos);
	}

	pos = s.find_last_not_of(WHITE_SPACE);
	if (pos != std::string::npos) {
		s = s.substr(0, pos + 1);
	}
}

bool compare_match_strength(const drm_card_info &a, const drm_card_info &b)
{
	return a.match_count > b.match_count;
}

void adjust_gpu_model(std::string &model)
{

	size_t first = model.find('[');
	size_t last = model.find_last_of(']');
	if ((last - first) > 1) {
		std::string adjusted_model = model.substr(first + 1, last - first - 1);
		model.assign(adjusted_model);
	}
}

bool get_distribution_info(std::string &distro, std::string &version)
{
	ifstream file;
	std::string line;
	const std::string flatpak_file = "/.flatpak-info";
	const std::string systemd_file = "/etc/os-release";

	distro = "";
	version = "";

	if (std::filesystem::exists(flatpak_file)) {

		file.open(flatpak_file);
		if (file.is_open()) {
			while (getline(file, line)) {
				if (line.compare(0, 16, "runtime=runtime/") == 0) {
					size_t pos = line.find('/');
					if (pos != string::npos && line.at(pos + 1) != '\0') {
						line.erase(0, pos + 1);

						std::regex fp_reg("[/]+");
						vector<std::string> fp_tokens(
							sregex_token_iterator(line.begin(), line.end(), fp_reg, -1),
							sregex_token_iterator());
						if (fp_tokens.size() >= 2) {
							auto token = begin(fp_tokens);
							distro = "Flatpak " + *token;
							token = next(fp_tokens.end(), -1);
							version = *token;
						} else {
							distro = "Flatpak unknown";
							version = "0";
							blog(LOG_DEBUG,
							     "%s: Format of 'runtime' entry unrecognized in file %s",
							     __FUNCTION__, flatpak_file.c_str());
						}
						break;
					}
				}
			}
			file.close();
		}
	} else if (std::filesystem::exists(systemd_file)) {

		file.open(systemd_file);
		if (file.is_open()) {
			while (getline(file, line)) {
				if (line.compare(0, 4, "NAME") == 0) {
					size_t pos = line.find('=');
					if (pos != std::string::npos && line.at(pos + 1) != '\0') {
						distro = line.substr(pos + 1);

						distro.erase(std::remove(distro.begin(), distro.end(), '"'),
							     distro.end());

						trim_ws(distro);
						continue;
					}
				}

				if (line.compare(0, 10, "VERSION_ID") == 0) {
					size_t pos = line.find('=');
					if (pos != std::string::npos && line.at(pos + 1) != '\0') {
						version = line.substr(pos + 1);

						version.erase(std::remove(version.begin(), version.end(), '"'),
							      version.end());

						trim_ws(version);
						continue;
					}
				}
			}
			file.close();
		}
	} else {
		blog(LOG_DEBUG, "%s: Failed to find host OS or flatpak info", __FUNCTION__);
		return false;
	}

	return true;
}

bool get_cpu_name(optional<std::string> &proc_name)
{
	ifstream file("/proc/cpuinfo");
	std::string line;
	int physical_id = -1;
	bool found_name = false;

	proc_name = "Unavailable";

	if (file.is_open()) {
		while (getline(file, line)) {
			if (line.compare(0, 10, "model name") == 0) {
				size_t pos = line.find(':');
				if (pos != std::string::npos && line.at(pos + 1) != '\0') {
					proc_name = line.substr(pos + 1);
					trim_ws((std::string &)proc_name);
					found_name = true;
					continue;
				}
			}

			if (line.compare(0, 11, "physical id") == 0) {
				size_t pos = line.find(':');
				if (pos != std::string::npos && line.at(pos + 1) != '\0') {
					physical_id = atoi(&line[pos + 1]);
					if (physical_id == 0 && found_name) {
						break;
					}
				}
			}
		}
		file.close();
	}
	return true;
}

bool get_cpu_freq(uint32_t &cpu_freq)
{
	ifstream freq_file;
	std::string line;

	freq_file.open("/sys/devices/system/cpu/cpu0/cpufreq/base_frequency");
	if (!freq_file.is_open()) {
		freq_file.open("/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq");
		if (!freq_file.is_open()) {
			return false;
		}
	}

	if (getline(freq_file, line)) {
		trim_ws(line);

		cpu_freq = atoi(line.c_str()) / 1000;
	} else {
		cpu_freq = 0;
	}
	freq_file.close();

	return true;
}

void get_drm_cards(std::vector<drm_card_info> &cards)
{
	struct drm_card_info dci;
	char *file_str = NULL;
	char buf[256];
	int len = 0;
	uint val = 0;

	std::string base_path = "/sys/class/drm/";
	std::string drm_path = base_path;
	size_t base_len = base_path.length();
	size_t node_len = 0;

	os_dir_t *dir = os_opendir(base_path.c_str());
	struct os_dirent *ent;

	while ((ent = os_readdir(dir)) != NULL) {
		std::string entry_name = ent->d_name;
		if (ent->directory && (entry_name.find("renderD") != std::string::npos)) {
			dci = {0};
			drm_path.resize(base_len);
			drm_path += ent->d_name;
			drm_path += "/device";

			if ((len = readlink(drm_path.c_str(), buf, sizeof(buf) - 1)) != -1) {

				buf[len] = '\0';
				dci.dbsf = buf;

				dci.dbsf.erase(std::remove(dci.dbsf.begin(), dci.dbsf.end(), '/'), dci.dbsf.end());
				dci.dbsf.erase(0, dci.dbsf.find_first_not_of("."));

				node_len = drm_path.length();

				drm_path += "/device";
				file_str = os_quick_read_utf8_file(drm_path.c_str());
				if (!file_str) {
					blog(LOG_ERROR, "Could not read from '%s'", drm_path.c_str());
					dci.device_id = 0;
				} else {

					sscanf(file_str + 2, "%x", &val);
					dci.device_id = val;
					bfree(file_str);
				}

				drm_path.resize(node_len);
				drm_path += "/vendor";
				file_str = os_quick_read_utf8_file(drm_path.c_str());
				if (!file_str) {
					blog(LOG_ERROR, "Could not read from '%s'", drm_path.c_str());
					dci.vendor_id = 0;
				} else {

					sscanf(file_str + 2, "%x", &val);
					dci.vendor_id = val;
					bfree(file_str);
				}

				drm_path.resize(node_len);
				drm_path += "/subsystem_vendor";
				file_str = os_quick_read_utf8_file(drm_path.c_str());
				if (!file_str) {
					dci.subsystem_vendor = 0;
				} else {

					sscanf(file_str + 2, "%x", &val);
					dci.subsystem_vendor = val;
					bfree(file_str);
				}

				drm_path.resize(node_len);
				drm_path += "/subsystem_device";
				file_str = os_quick_read_utf8_file(drm_path.c_str());
				if (!file_str) {
					dci.subsystem_device = 0;
				} else {

					sscanf(file_str + 2, "%x", &val);
					dci.subsystem_device = val;
					bfree(file_str);
				}

				drm_path.resize(node_len);
				drm_path += "/mem_info_vram_total";
				file_str = os_quick_read_utf8_file(drm_path.c_str());
				if (!file_str) {
					dci.dedicated_vram_total = 0;
				} else {
					sscanf(file_str, "%lu", &dci.dedicated_vram_total);
					bfree(file_str);
				}

				drm_path.resize(node_len);
				drm_path += "/mem_info_gtt_total";
				file_str = os_quick_read_utf8_file(drm_path.c_str());
				if (!file_str) {
					dci.shared_system_memory_total = 0;
				} else {
					sscanf(file_str, "%lu", &dci.shared_system_memory_total);
					bfree(file_str);
				}

				cards.push_back(dci);
				blog(LOG_DEBUG,
				     "%s: drm_adapter_info: PCI B:D:S:F: %s, device_id:0x%x,"
				     "vendor_id:0x%x, sub_device:0x%x, sub_vendor:0x%x,"
				     "vram_total: %lu, sys_memory: %lu",
				     __FUNCTION__, dci.dbsf.c_str(), dci.device_id, dci.vendor_id, dci.subsystem_device,
				     dci.subsystem_vendor, dci.dedicated_vram_total, dci.shared_system_memory_total);
			} else {
				blog(LOG_DEBUG, "%s: Failed to read symlink for %s", __FUNCTION__, drm_path.c_str());
			}
		}
	}
	os_closedir(dir);
}

std::optional<std::vector<GoLiveApi::Gpu>> system_gpu_data()
{
	std::vector<GoLiveApi::Gpu> adapter_info;
	GoLiveApi::Gpu gpu{};
	std::string gs_driver_version;
	std::string gs_device_renderer;
	uint64_t dedicated_video_memory = 0;
	uint64_t shared_system_memory = 0;

	std::vector<drm_card_info> drm_cards;
	struct pci_access *pacc;
	pacc = pci_alloc();
	pci_init(pacc);
	char slot[256];

	obs_enter_graphics();
	if (const char *driver = gs_get_driver_version())
		gs_driver_version = driver;
	if (const char *renderer = gs_get_renderer())
		gs_device_renderer = renderer;
	dedicated_video_memory = gs_get_gpu_dmem() * 1024;
	shared_system_memory = gs_get_gpu_smem() * 1024;
	obs_leave_graphics();

	std::regex ws_reg("[\\s]+");
	vector<std::string> gpu_tokens(sregex_token_iterator(gs_device_renderer.begin(), gs_device_renderer.end(),
							     ws_reg, -1),
				       sregex_token_iterator());

	constexpr std::string_view EXTRA_CHARS = ",()[]{}";
	for (auto token = begin(gpu_tokens); token != end(gpu_tokens); ++token) {
		for (unsigned int i = 0; i < EXTRA_CHARS.size(); ++i) {
			token->erase(std::remove(token->begin(), token->end(), EXTRA_CHARS[i]), token->end());
		}

		std::transform(token->begin(), token->end(), token->begin(), ::tolower);
		blog(LOG_DEBUG, "%s: gpu_token: '%s'", __FUNCTION__, token->c_str());
	}

	pci_scan_bus(pacc);

	get_drm_cards(drm_cards);
	blog(LOG_DEBUG, "Number of GPUs detected: %lu", drm_cards.size());

	for (auto card = begin(drm_cards); card != end(drm_cards); ++card) {
		struct pci_dev *pdev;
		struct pci_filter pfilter;
		char namebuf[1024];

		strncpy(slot, card->dbsf.c_str(), sizeof(slot));

		pci_filter_init(pacc, &pfilter);
		if (pci_filter_parse_slot(&pfilter, slot)) {
			blog(LOG_DEBUG, "%s: pci_filter_parse_slot() failed", __FUNCTION__);
			continue;
		}

		for (pdev = pacc->devices; pdev; pdev = pdev->next) {
			if (pci_filter_match(&pfilter, pdev)) {
				pci_fill_info(pdev, PCI_FILL_IDENT);
				card->device_name =
					pci_lookup_name(pacc, namebuf, sizeof(namebuf),
							PCI_LOOKUP_DEVICE | PCI_LOOKUP_CACHE | PCI_LOOKUP_NETWORK,
							pdev->vendor_id, pdev->device_id);
				card->vendor_name =
					pci_lookup_name(pacc, namebuf, sizeof(namebuf),
							PCI_LOOKUP_VENDOR | PCI_LOOKUP_CACHE | PCI_LOOKUP_NETWORK,
							pdev->vendor_id, pdev->device_id);
				blog(LOG_DEBUG, "libpci lookup: device_name: %s, vendor_name: %s",
				     card->device_name.c_str(), card->vendor_name.c_str());
				break;
			}
		}
	}
	pci_cleanup(pacc);

	for (auto card = begin(drm_cards); card != end(drm_cards); ++card) {
		card->match_count = 0;
		for (auto token = begin(gpu_tokens); token != end(gpu_tokens); ++token) {
			std::string card_device_name = card->device_name;
			std::string card_gpu_vendor = card->vendor_name;
			std::transform(card_device_name.begin(), card_device_name.end(), card_device_name.begin(),
				       ::tolower);
			std::transform(card_gpu_vendor.begin(), card_gpu_vendor.end(), card_gpu_vendor.begin(),
				       ::tolower);

			std::size_t found = card_device_name.find(*token);
			if (found != std::string::npos) {
				card->match_count++;
				blog(LOG_DEBUG, "Found %s in PCI device name", (*token).c_str());
			}

			found = card_gpu_vendor.find(*token);
			if (found != std::string::npos) {
				card->match_count++;
				blog(LOG_DEBUG, "Found %s in PCI vendor name", (*token).c_str());
			}
		}
	}

	std::sort(drm_cards.begin(), drm_cards.end(), compare_match_strength);
	if ((drm_cards.size() > 1) && (std::next(begin(drm_cards))->match_count) >= begin(drm_cards)->match_count) {
		blog(LOG_WARNING, "%s: Ambiguous GPU association. Possible incorrect sort order.", __FUNCTION__);
		for (auto card = begin(drm_cards); card != end(drm_cards); ++card) {
			blog(LOG_DEBUG, "Total matches for card %s: %u", card->device_name.c_str(), card->match_count);
		}
	}

	for (auto card = begin(drm_cards); card != end(drm_cards); ++card) {
		gpu.device_id = card->device_id;
		gpu.vendor_id = card->vendor_id;
		gpu.model = card->device_name;
		adjust_gpu_model(gpu.model);

		if (card == begin(drm_cards)) {

			gpu.driver_version = gs_driver_version;
			gpu.dedicated_video_memory = dedicated_video_memory;
			gpu.shared_system_memory = shared_system_memory;
		} else {

			gpu.driver_version = "Unknown";

			gpu.dedicated_video_memory = card->dedicated_vram_total;
			gpu.shared_system_memory = card->shared_system_memory_total;
		}
		adapter_info.push_back(gpu);
	}

	return adapter_info;
}
}

void system_info(GoLiveApi::Capabilities &capabilities)
{

	capabilities.gpu = system_gpu_data();

	{
		auto &cpu_data = capabilities.cpu;
		cpu_data.physical_cores = os_get_physical_cores();
		cpu_data.logical_cores = os_get_logical_cores();

		if (!get_cpu_name(cpu_data.name)) {
			cpu_data.name = "Unknown";
		}

		uint32_t cpu_freq;
		if (get_cpu_freq(cpu_freq)) {
			cpu_data.speed = cpu_freq;
		} else {
			cpu_data.speed = 0;
		}
	}

	{
		auto &memory_data = capabilities.memory;
		memory_data.total = os_get_sys_total_size();
		memory_data.free = os_get_sys_free_size();
	}

	UNUSED_PARAMETER(capabilities.gaming_features);

	{
		auto &system_data = capabilities.system;

		if (!get_distribution_info(system_data.name, system_data.release)) {
			system_data.name = "Linux-based distribution";
			system_data.release = "unknown";
		}

		struct utsname utsinfo;
		static const uint16_t max_sys_data_version_sz = 128;
		if (uname(&utsinfo) == 0) {

			system_data.bits = strstr(utsinfo.machine, "64") ? 64 : 32;

			system_data.arm = strstr(utsinfo.machine, "aarch") ? true : false;

			system_data.version = utsinfo.sysname;
			system_data.version.append(" ");
			system_data.version.append(utsinfo.release);
			system_data.version.append(" ");
			system_data.version.append(utsinfo.version);

			if (system_data.version.size() > max_sys_data_version_sz) {
				system_data.version.resize(max_sys_data_version_sz);
			}
		} else {
			UNUSED_PARAMETER(system_data.bits);
			UNUSED_PARAMETER(system_data.arm);
			system_data.version = "unknown";
		}

		UNUSED_PARAMETER(system_data.build);
		UNUSED_PARAMETER(system_data.revision);

		system_data.armEmulation = os_get_emulation_status();
	}
}
