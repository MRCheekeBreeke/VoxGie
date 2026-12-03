#include "voxgie/settings.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#define CHECK(x) do { if(!(x)) {std::cerr<<"FAIL "<<__LINE__<<" "<<#x<<'\n';return 1;} } while(0)
int main(int argc,char** argv) {
    using namespace voxgie;
    if(argc!=2)return 1;
    const std::filesystem::path path=argv[1];std::filesystem::remove(path);
    auto defaults=load_settings(path);
    CHECK(defaults.renderer==1 && !defaults.vsync && defaults.vulkan_width==960);
    {std::ofstream f(path);f<<"renderer 0\nvsync 1\nvulkan_width 640\n";}
    auto migrated=load_settings(path);
    CHECK(migrated.renderer==1 && migrated.vsync && migrated.vulkan_width==640);
    migrated.renderer=2;migrated.vsync=false;migrated.vulkan_width=480;
    std::string error;CHECK(save_settings(path,migrated,error));
    auto restored=load_settings(path);
    CHECK(restored.renderer==2 && !restored.vsync && restored.vulkan_width==480);
    {std::ofstream f(path);f<<"renderer 99\nvsync 9\nvulkan_width 123\n";}
    auto invalid=load_settings(path);
    CHECK(invalid.renderer==1 && !invalid.vsync && invalid.vulkan_width==960);
    std::filesystem::remove(path);std::cout<<"GPU settings migration, VSync and Vulkan resolution verified\n";
}
