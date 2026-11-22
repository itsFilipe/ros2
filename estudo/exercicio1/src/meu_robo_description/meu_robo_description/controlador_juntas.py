#!/usr/bin/env python3
import math
import rclpy
from rclpy.node import Node
from sensor_msgs.msg import JointState
from geometry_msgs.msg import TransformStamped
from tf2_ros import Buffer, TransformListener, TransformBroadcaster, TransformException


class ControladorJuntasNode(Node):
    """
    Nó ROS 2 em Python que demonstra o ciclo completo de TF + URDF:
    1. PUBLICA em /joint_states: Gira as rodas e faz a câmera escanear como um radar.
    2. PUBLICA no /tf (TransformBroadcaster): Move o robô pelo chão (odom -> base_footprint).
    3. ESCUTA o /tf (TransformListener): Consulta onde a câmera está no mundo (odom -> camera_link)!
    """

    def __init__(self):
        super().__init__('controlador_juntas')

        # 1. Publicador de Estados das Juntas (/joint_states)
        self.joint_pub = self.create_publisher(JointState, 'joint_states', 10)

        # 2. Publicador de TF Dinâmica (TransformBroadcaster) -> Faz o robô andar pelo chão (odom -> base_footprint)
        self.tf_broadcaster = TransformBroadcaster(self)

        # 3. Leitor de TF (Buffer + TransformListener)
        self.tf_buffer = Buffer()
        self.tf_listener = TransformListener(self.tf_buffer, self)

        # Variáveis de controle do movimento
        self.tempo = 0.0
        self.angulo_roda = 0.0

        # Timer a 30 Hz para animar as juntas e a posição do robô no mundo
        self.timer = self.create_timer(1.0 / 30.0, self.atualizar_robo)

        # Timer a 1 Hz para mostrar a leitura do TF no terminal
        self.timer_tf = self.create_timer(1.0, self.ler_tf_camera)

        self.get_logger().info('Nó Controlador iniciado! Dica: Mude o Fixed Frame no RViz2 para "odom"!')

    def atualizar_robo(self):
        agora = self.get_clock().now().to_msg()
        self.tempo += 1.0 / 30.0
        self.angulo_roda += 0.15  # Gira as rodas

        # --- PARTE A: Publicar os ângulos das juntas internas (/joint_states) ---
        angulo_camera = (math.pi / 2.0) * math.sin(self.tempo * 2.0)

        msg = JointState()
        msg.header.stamp = agora
        msg.name = [
            'roda_esquerda_joint',
            'roda_direita_joint',
            'pescoco_camera_joint',
        ]
        msg.position = [
            self.angulo_roda,
            self.angulo_roda,
            angulo_camera,
        ]
        self.joint_pub.publish(msg)

        # --- PARTE B: Publicar a TF do robô andando no chão (odom -> base_footprint) ---
        # Vamos fazer o robô andar em um círculo de raio 0.6 metros!
        raio_circulo = 0.6
        vel_angular = 0.5
        ang_robo = self.tempo * vel_angular

        t = TransformStamped()
        t.header.stamp = agora
        t.header.frame_id = 'odom'               # Pai: Mundo fixo onde o robô ligou
        t.child_frame_id = 'base_footprint'      # Filho: Sombra do robô no chão

        # Posição X e Y no círculo
        t.transform.translation.x = raio_circulo * math.cos(ang_robo)
        t.transform.translation.y = raio_circulo * math.sin(ang_robo)
        t.transform.translation.z = 0.0

        # O robô aponta na direção tangente ao círculo (ang_robo + 90 graus)
        yaw = ang_robo + (math.pi / 2.0)
        t.transform.rotation.x = 0.0
        t.transform.rotation.y = 0.0
        t.transform.rotation.z = math.sin(yaw / 2.0)
        t.transform.rotation.w = math.cos(yaw / 2.0)

        # Envia a transformação odom -> base_footprint para o /tf!
        self.tf_broadcaster.sendTransform(t)

    def ler_tf_camera(self):
        """
        Agora perguntamos: 'Onde está a camera_link em relação ao MUNDO (odom)?'
        O TF soma sozinho: odom -> base_footprint -> base_link -> laser_link -> camera_link!
        """
        try:
            transform = self.tf_buffer.lookup_transform(
                'odom',            # Pai: O Mundo fixo!
                'camera_link',     # Filho: A câmera lá no topo do robô!
                rclpy.time.Time()
            )

            pos = transform.transform.translation
            rot = transform.transform.rotation
            yaw_graus = math.degrees(2.0 * math.atan2(rot.z, rot.w))

            self.get_logger().info(
                f'[TF odom -> camera_link] '
                f'Posição no Mundo: (x={pos.x:+.2f}m, y={pos.y:+.2f}m, z={pos.z:.2f}m) | '
                f'Direção no Mundo: {yaw_graus:+.1f}°'
            )
        except TransformException as ex:
            self.get_logger().warn(f'Aguardando árvore de TF: {ex}')


def main(args=None):
    rclpy.init(args=args)
    node = ControladorJuntasNode()
    try:
        rclpy.spin(node)
    except KeyboardInterrupt:
        pass
    finally:
        node.destroy_node()
        rclpy.shutdown()


if __name__ == '__main__':
    main()
