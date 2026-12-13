cmake_minimum_required(VERSION 3.16)
project(rt_echo)

if(CMAKE_COMPILER_IS_GNUCXX OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  add_compile_options(-O3 -Wall -Wextra -Wpedantic)
endif()

find_package(ament_cmake REQUIRED)
find_package(rclcpp REQUIRED)
find_package(std_msgs REQUIRED)

add_executable(rt_echo_node src/rt_echo_node.cpp)
ament_target_dependencies(rt_echo_node rclcpp std_msgs)

install(TARGETS rt_echo_node
  DESTINATION lib/${PROJECT_NAME})

ament_package()
