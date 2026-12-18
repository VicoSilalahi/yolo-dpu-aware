#include <librealsense2/rs.hpp>
#include <iostream>
#include <cstdlib>

// Enable/disable the RealSense IR emitter via librealsense directly.
// The realsense2_camera v4.59.2 build on the Kria does not expose
// depth_module.emitter_enabled as a ROS parameter, so call this before
// starting the camera node. Usage: set_emitter 0|1
int main(int argc, char** argv) {
    int value = 0;
    if (argc > 1) value = std::atoi(argv[1]);
    rs2::context ctx;
    auto devs = ctx.query_devices();
    if (devs.size() == 0) {
        std::cerr << "No RealSense device found\n";
        return 1;
    }
    rs2::device dev = devs.front();
    bool found = false;
    for (auto&& s : dev.query_sensors()) {
        if (s.supports(RS2_OPTION_EMITTER_ENABLED)) {
            found = true;
            std::cout << "Sensor: " << s.get_info(RS2_CAMERA_INFO_NAME)
                      << " current emitter=" << s.get_option(RS2_OPTION_EMITTER_ENABLED)
                      << " setting=" << value << std::endl;
            s.set_option(RS2_OPTION_EMITTER_ENABLED, static_cast<float>(value));
            std::cout << "  after=" << s.get_option(RS2_OPTION_EMITTER_ENABLED) << std::endl;
        }
    }
    if (!found) std::cerr << "No sensor supports RS2_OPTION_EMITTER_ENABLED\n";
    return found ? 0 : 1;
}
