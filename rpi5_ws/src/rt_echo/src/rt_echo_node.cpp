// ============================================================================
// Standard & ROS 2 C++ Client Library Headers
// [FROM: Standard ROS 2 Jazzy rclcpp minimal publisher/subscriber examples]
// ============================================================================
#include <memory>                                // std::make_shared for node instantiation
#include "rclcpp/rclcpp.hpp"                     // Core ROS 2 C++ API (Node, Publisher, Subscription, QoS)
#include "std_msgs/msg/u_int8_multi_array.hpp"   // Message type matching ESP32-S3's std_msgs__msg__UInt8MultiArray

// ============================================================================
// RtEchoNode Class [PATTERN FROM: rclcpp minimal pub/sub]
// ============================================================================
class RtEchoNode : public rclcpp::Node {
public:
  // Constructor: registers the node name "rt_echo_node" in the ROS 2 DDS graph
  RtEchoNode() : Node("rt_echo_node") {
    // Declare a runtime parameter "reliable" (defaults to false -> BEST_EFFORT).
    // Lets us switch between BEST_EFFORT and RELIABLE via CLI without recompiling:
    //   ros2 run rt_echo rt_echo_node --ros-args -p reliable:=true
    bool reliable = this->declare_parameter<bool>("reliable", false);

    // Configure DDS QoS to match the micro-ROS client on ESP32-S3.
    // KeepLast(1) keeps only the newest message in the DDS history queue (lowest latency).
    // 10 to avoid losing acks in quick bursts
    auto qos = rclcpp::QoS(rclcpp::KeepLast(10));
    if (reliable) {
      qos.reliable();
      RCLCPP_INFO(this->get_logger(), "QoS: RELIABLE");
    } else {
      qos.best_effort();
      RCLCPP_INFO(this->get_logger(), "QoS: BEST_EFFORT");
    }

    // [FROM: rclcpp pub/sub pattern] Create publisher on /rt_pong using selected QoS
    pub_ = this->create_publisher<std_msgs::msg::UInt8MultiArray>("/rt_pong", qos);

    // [FROM: rclcpp sub pattern + CUSTOM immediate echo lambda]
    // Whenever /rt_ping arrives from micro-ROS Agent, immediately re-publish the exact
    // SharedPtr message onto /rt_pong without copying or modifying payload bytes ([seq, t0_us])
    sub_ = this->create_subscription<std_msgs::msg::UInt8MultiArray>(
      "/rt_ping", qos,
      [this](const std_msgs::msg::UInt8MultiArray::SharedPtr msg) {
        pub_->publish(*msg);
      });

    RCLCPP_INFO(this->get_logger(), "rt_echo_node listening on /rt_ping -> /rt_pong");
  }

private:
  rclcpp::Publisher<std_msgs::msg::UInt8MultiArray>::SharedPtr pub_;     // Echo output handle
  rclcpp::Subscription<std_msgs::msg::UInt8MultiArray>::SharedPtr sub_;  // Ping input handle
};

// ============================================================================
// Entry Point [FROM: Standard ROS 2 rclcpp main()]
// ============================================================================
int main(int argc, char **argv) {
  rclcpp::init(argc, argv);                         // Initialize ROS 2 / FastDDS middleware
  rclcpp::spin(std::make_shared<RtEchoNode>());     // Block and dispatch subscription callbacks as messages arrive
  rclcpp::shutdown();                               // Cleanly tear down DDS entities on Ctrl+C
  return 0;
}
