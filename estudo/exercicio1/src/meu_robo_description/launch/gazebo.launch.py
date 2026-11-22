import os
from ament_index_python.packages import get_package_share_directory
from launch import LaunchDescription
from launch.actions import IncludeLaunchDescription
from launch.launch_description_sources import PythonLaunchDescriptionSource
from launch_ros.actions import Node
import xacro


def generate_launch_description():
    pkg_path = get_package_share_directory('meu_robo_description')
    ros_gz_sim_path = get_package_share_directory('ros_gz_sim')

    xacro_file = os.path.join(pkg_path, 'urdf', 'meu_robo.urdf.xacro')
    robot_description_xml = xacro.process_file(xacro_file).toxml()
    rviz_config_file = os.path.join(pkg_path, 'rviz', 'urdf_config.rviz')

    # 1. Inicia o Gazebo Harmonic (gz sim) com um mundo vazio já rodando (-r empty.sdf)
    gazebo = IncludeLaunchDescription(
        PythonLaunchDescriptionSource(
            os.path.join(ros_gz_sim_path, 'launch', 'gz_sim.launch.py')
        ),
        launch_arguments={'gz_args': '-r empty.sdf'}.items(),
    )

    # 2. robot_state_publisher (Lê o nosso URDF/Xacro e publica os TFs usando o relógio do Gazebo)
    node_robot_state_publisher = Node(
        package='robot_state_publisher',
        executable='robot_state_publisher',
        output='screen',
        parameters=[{
            'robot_description': robot_description_xml,
            'use_sim_time': True,
        }]
    )

    # 3. Faz o "Spawn" (materializa) o nosso robô dentro do mundo 3D do Gazebo!
    spawn_robo = Node(
        package='ros_gz_sim',
        executable='create',
        arguments=[
            '-topic', 'robot_description',
            '-name', 'robo_estudo',
            '-z', '0.02',
        ],
        output='screen',
    )

    # 4. Ponte ROS 2 <-> Gazebo (ros_gz_bridge)
    # Conecta os tópicos internos do Gazebo Harmonic com os tópicos do ROS 2 Jazzy!
    bridge = Node(
        package='ros_gz_bridge',
        executable='parameter_bridge',
        arguments=[
            # Relógio da simulação (Gazebo -> ROS 2)
            '/clock@rosgraph_msgs/msg/Clock[gz.msgs.Clock',
            # Comando de velocidade para os motores das rodas (ROS 2 <-> Gazebo)
            '/cmd_vel@geometry_msgs/msg/Twist@gz.msgs.Twist',
            # Odometria calculada pelo giro das rodas (Gazebo -> ROS 2)
            '/odom@nav_msgs/msg/Odometry[gz.msgs.Odometry',
            # Transformação dinâmica odom -> base_footprint (Gazebo -> ROS 2)
            '/tf@tf2_msgs/msg/TFMessage[gz.msgs.Pose_V',
            # Ângulo real das rodas e juntas (Gazebo -> ROS 2)
            '/joint_states@sensor_msgs/msg/JointState[gz.msgs.Model',
        ],
        output='screen',
    )

    # 5. RViz2 sincronizado com o Gazebo
    node_rviz2 = Node(
        package='rviz2',
        executable='rviz2',
        output='screen',
        arguments=['-d', rviz_config_file],
        parameters=[{'use_sim_time': True}],
    )

    return LaunchDescription([
        gazebo,
        node_robot_state_publisher,
        spawn_robo,
        bridge,
        node_rviz2,
    ])
