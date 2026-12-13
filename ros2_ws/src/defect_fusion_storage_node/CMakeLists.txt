cmake_minimum_required(VERSION 3.8)
project(defect_fusion_storage_node)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra)

find_package(ament_cmake REQUIRED)
find_package(rclcpp REQUIRED)
find_package(std_msgs REQUIRED)
find_package(sensor_msgs REQUIRED)
find_package(geometry_msgs REQUIRED)
find_package(cv_bridge REQUIRED)
find_package(tf2 REQUIRED)
find_package(tf2_ros REQUIRED)
find_package(tf2_geometry_msgs REQUIRED)
find_package(inspection_interfaces REQUIRED)
find_package(OpenCV REQUIRED)
find_package(SQLite3 REQUIRED)

add_library(fusion_storage_core
  src/record_binder.cpp
  src/spatial_deduplicator.cpp
  src/sqlite_store.cpp
)
target_include_directories(fusion_storage_core PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>
  ${OpenCV_INCLUDE_DIRS}
)
target_link_libraries(fusion_storage_core
  ${OpenCV_LIBS}
  SQLite::SQLite3
)
ament_target_dependencies(fusion_storage_core
  rclcpp geometry_msgs tf2 tf2_ros tf2_geometry_msgs inspection_interfaces
)

add_executable(defect_fusion_storage_node src/defect_fusion_storage_node.cpp)
target_link_libraries(defect_fusion_storage_node fusion_storage_core)
ament_target_dependencies(defect_fusion_storage_node
  rclcpp std_msgs sensor_msgs geometry_msgs cv_bridge tf2_ros inspection_interfaces
)

install(TARGETS fusion_storage_core defect_fusion_storage_node
  DESTINATION lib/${PROJECT_NAME}
)
install(DIRECTORY include/ DESTINATION include)

if(BUILD_TESTING)
  find_package(ament_cmake_gtest REQUIRED)
  ament_add_gtest(test_spatial_deduplicator test/test_spatial_deduplicator.cpp)
  target_link_libraries(test_spatial_deduplicator fusion_storage_core)
endif()

ament_package()
