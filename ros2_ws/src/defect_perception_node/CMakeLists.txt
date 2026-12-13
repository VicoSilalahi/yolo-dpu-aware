cmake_minimum_required(VERSION 3.8)
project(defect_perception_node)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra)

option(ENABLE_DPU "Enable VART/XIR DPU inference (OFF for x86_64 stub fallback)" ON)

find_package(ament_cmake REQUIRED)
find_package(rclcpp REQUIRED)
find_package(sensor_msgs REQUIRED)
find_package(std_msgs REQUIRED)
find_package(cv_bridge REQUIRED)
find_package(inspection_interfaces REQUIRED)
find_package(OpenCV REQUIRED)

set(DPU_FOUND FALSE)
if(ENABLE_DPU)
  find_path(VART_INCLUDE_DIR vart/runner.hpp)
  find_library(VART_LIB vart-runner)
  find_library(XIR_LIB xir)
  if(VART_INCLUDE_DIR AND VART_LIB AND XIR_LIB)
    set(DPU_FOUND TRUE)
    message(STATUS "VART/XIR found: building with ENABLE_DPU=1")
  else()
    message(WARNING "VART/XIR not found: falling back to ENABLE_DPU=OFF stub mode")
  endif()
else()
  message(STATUS "ENABLE_DPU=OFF: building in stub mode")
endif()

add_library(perception_core
  src/seg_decoder.cpp
  src/annotator.cpp
  src/dpu_engine.cpp
  src/metric_quantifier.cpp
)
target_include_directories(perception_core PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>
  ${OpenCV_INCLUDE_DIRS}
)
target_link_libraries(perception_core ${OpenCV_LIBS})

if(DPU_FOUND)
  target_compile_definitions(perception_core PUBLIC ENABLE_DPU=1)
  target_include_directories(perception_core PRIVATE ${VART_INCLUDE_DIR})
  target_link_libraries(perception_core ${VART_LIB} ${XIR_LIB} pthread)
endif()

add_executable(defect_perception_node src/defect_perception_node.cpp)
target_link_libraries(defect_perception_node perception_core)
ament_target_dependencies(defect_perception_node
  rclcpp sensor_msgs std_msgs cv_bridge inspection_interfaces
)

install(TARGETS perception_core defect_perception_node
  DESTINATION lib/${PROJECT_NAME}
)
install(DIRECTORY include/ DESTINATION include)
install(DIRECTORY launch config DESTINATION share/${PROJECT_NAME})

if(BUILD_TESTING)
  find_package(ament_cmake_gtest REQUIRED)
  ament_add_gtest(test_metric_quantifier test/test_metric_quantifier.cpp)
  target_link_libraries(test_metric_quantifier perception_core)
endif()

ament_package()
