#!/usr/bin/env python3
import rclpy
from rclpy.node import Node
from geometry_msgs.msg import Twist


class PilotoAutomaticoNode(Node):
    """
    Nó ROS 2 que envia comandos de velocidade (/cmd_vel) para fazer o robô
    andar de verdade na física do Gazebo (ou no robô real)!
    """

    def __init__(self):
        super().__init__('piloto_automatico')
        self.cmd_pub = self.create_publisher(Twist, '/cmd_vel', 10)
        self.timer = self.create_timer(0.1, self.enviar_velocidade)
        self.get_logger().info('Piloto Automático iniciado! Enviando velocidade em /cmd_vel...')

    def enviar_velocidade(self):
        msg = Twist()
        # Velocidade para frente (Eixo X = 0.25 m/s)
        msg.linear.x = 0.25
        # Velocidade de curva para a esquerda (Eixo Z = 0.4 rad/s)
        msg.angular.z = 0.40
        self.cmd_pub.publish(msg)


def main(args=None):
    rclpy.init(args=args)
    node = PilotoAutomaticoNode()
    try:
        rclpy.spin(node)
    except KeyboardInterrupt:
        pass
    finally:
        node.destroy_node()
        rclpy.shutdown()


if __name__ == '__main__':
    main()
