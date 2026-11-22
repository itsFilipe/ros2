import os
from ament_index_python.packages import get_package_share_directory
from launch import LaunchDescription
from launch_ros.actions import Node
import xacro


def generate_launch_description():
    # 1. Encontra o caminho instalado do nosso pacote 'meu_robo_description'
    pkg_path = get_package_share_directory('meu_robo_description')

    # 2. Caminho completo até o nosso arquivo principal .urdf.xacro
    xacro_file = os.path.join(pkg_path, 'urdf', 'meu_robo.urdf.xacro')

    # 3. Converte o arquivo .xacro em XML puro (URDF) em memória
    robot_description_xml = xacro.process_file(xacro_file).toxml()

    # 4. Nó 1: robot_state_publisher (Recebe o URDF e publica a árvore de TF!)
    node_robot_state_publisher = Node(
        package='robot_state_publisher',
        executable='robot_state_publisher',
        output='screen',
        parameters=[{'robot_description': robot_description_xml}]
    )

    # 5. Nó 2: joint_state_publisher_gui (Barrinhas para girar as juntas no teste)
    node_joint_state_publisher_gui = Node(
        package='joint_state_publisher_gui',
        executable='joint_state_publisher_gui',
        output='screen'
    )

    # 6. Nó 3: RViz2 (Visualizador 3D já configurado com Fixed Frame = base_footprint, RobotModel e TF)
    rviz_config_file = os.path.join(pkg_path, 'rviz', 'urdf_config.rviz')
    node_rviz2 = Node(
        package='rviz2',
        executable='rviz2',
        output='screen',
        arguments=['-d', rviz_config_file]
    )

    return LaunchDescription([
        node_robot_state_publisher,
        node_joint_state_publisher_gui,
        node_rviz2,
    ])
