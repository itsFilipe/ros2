import os
from ament_index_python.packages import get_package_share_directory
from launch import LaunchDescription
from launch_ros.actions import Node
import xacro


def generate_launch_description():
    pkg_path = get_package_share_directory('meu_robo_description')
    xacro_file = os.path.join(pkg_path, 'urdf', 'meu_robo.urdf.xacro')
    robot_description_xml = xacro.process_file(xacro_file).toxml()
    rviz_config_file = os.path.join(pkg_path, 'rviz', 'urdf_config.rviz')

    # 1. Nó robot_state_publisher (Lê o URDF e publica os TFs)
    node_robot_state_publisher = Node(
        package='robot_state_publisher',
        executable='robot_state_publisher',
        output='screen',
        parameters=[{'robot_description': robot_description_xml}]
    )

    # 2. NOSSO NÓ EM PYTHON! (Substitui o joint_state_publisher_gui manual!)
    node_controlador_juntas = Node(
        package='meu_robo_description',
        executable='controlador_juntas',
        output='screen'
    )

    # 3. RViz2 configurado
    node_rviz2 = Node(
        package='rviz2',
        executable='rviz2',
        output='screen',
        arguments=['-d', rviz_config_file]
    )

    return LaunchDescription([
        node_robot_state_publisher,
        node_controlador_juntas,
        node_rviz2,
    ])
