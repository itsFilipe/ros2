import os
from glob import glob
from setuptools import find_packages, setup

package_name = 'meu_robo_description'

setup(
    name=package_name,
    version='0.1.0',
    packages=find_packages(exclude=['test']),
    data_files=[
        ('share/ament_index/resource_index/packages',
            ['resource/' + package_name]),
        ('share/' + package_name, ['package.xml']),
        # Instala todos os arquivos da pasta launch/
        (os.path.join('share', package_name, 'launch'), glob('launch/*.launch.py')),
        # Instala todos os arquivos da pasta urdf/
        (os.path.join('share', package_name, 'urdf'), glob('urdf/*')),
        # Instala a configuracao do RViz2 (pasta rviz/)
        (os.path.join('share', package_name, 'rviz'), glob('rviz/*.rviz')),
    ],
    install_requires=['setuptools'],
    zip_safe=True,
    maintainer='filipe',
    maintainer_email='filipe@estudo.local',
    description='Pacote de descricao URDF/Xacro e simulacao do nosso robo de estudo',
    license='MIT',
    entry_points={
        'console_scripts': [
            'controlador_juntas = meu_robo_description.controlador_juntas:main',
            'piloto_automatico = meu_robo_description.piloto_automatico:main',
        ],
    },
)
