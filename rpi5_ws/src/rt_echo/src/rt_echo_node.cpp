#include <memory>
#include "rclcpp/rclcpp.hpp"
#include "std_msgs/msg/u_int8_multi_array.hpp"

class RtEchoNode : public rclcpp::Node {
public:
  RtEchoNode() : Node("rt_echo_node") {
    bool reliable = this->declare_parameter<bool>("reliable", false);

    auto qos = rclcpp::QoS(rclcpp::KeepLast(1));
    if (reliable) {
      qos.reliable();
      RCLCPP_INFO(this->get_logger(), "QoS: RELIABLE");
    } else {
      qos.best_effort();
      RCLCPP_INFO(this->get_logger(), "QoS: BEST_EFFORT");
    }

    pub_ = this->create_publisher<std_msgs::msg::UInt8MultiArray>("/rt_pong", qos);
    sub_ = this->create_subscription<std_msgs::msg::UInt8MultiArray>(
      "/rt_ping", qos,
      [this](const std_msgs::msg::UInt8MultiArray::SharedPtr msg) {
        pub_->publish(*msg);
      });

    RCLCPP_INFO(this->get_logger(), "rt_echo_node listening on /rt_ping -> /rt_pong");
  }

private:
  rclcpp::Publisher<std_msgs::msg::UInt8MultiArray>::SharedPtr pub_;
  rclcpp::Subscription<std_msgs::msg::UInt8MultiArray>::SharedPtr sub_;
};

int main(int argc, char **argv) {
  rclcpp::init(argc, argv);
  rclcpp::spin(std::make_shared<RtEchoNode>());
  rclcpp::shutdown();
  return 0;
}
