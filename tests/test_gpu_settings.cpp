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
    CHECK(defaults.renderer==1 && !defaults.vsync);
    {std::ofstream f(path);f<<"renderer 0\nvsync 1\nvulkan_width 640\n";}
    auto migrated=load_settings(path);
    CHECK(migrated.renderer==1 && migrated.vsync);
    {std::ofstream f(path);f<<"renderer 2\nvsync 1\nfullscreen 1\ndistance 16\nvulkan_width 640\n";}
    migrated=load_settings(path);CHECK(migrated.renderer==1 && migrated.vsync && migrated.fullscreen && migrated.distance==16);
    migrated.renderer=2;migrated.vsync=false;
    std::string error;CHECK(save_settings(path,migrated,error));
    {std::ifstream in(path);std::string saved((std::istreambuf_iterator<char>(in)),{});CHECK(saved.find("renderer 1\n")!=std::string::npos && saved.find("vulkan_width")==std::string::npos);}
    auto restored=load_settings(path);
    CHECK(restored.renderer==1 && !restored.vsync);
    {std::ofstream f(path);f<<"renderer 99\nvsync 9\nvulkan_width 123\n";}
    auto invalid=load_settings(path);
    CHECK(invalid.renderer==1 && !invalid.vsync);
    std::filesystem::remove(path);std::cout<<"Legacy renderer settings migrate to OpenGL, VSync verified\n";
}
