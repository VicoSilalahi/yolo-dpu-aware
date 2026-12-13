from setuptools import find_packages, setup

package_name = 'comm_telemetry_node'

setup(
    name=package_name,
    version='0.1.0',
    packages=find_packages(exclude=['test']),
    data_files=[
        ('share/ament_index/resource_index/packages', ['resource/' + package_name]),
        ('share/' + package_name, ['package.xml']),
    ],
    install_requires=['setuptools'],
    zip_safe=True,
    maintainer='vico',
    maintainer_email='vico@todo.todo',
    description='Sub-system 5: Communication and Telemetry Bridge for KV260',
    license='MIT',
    tests_require=['pytest'],
    entry_points={
        'console_scripts': [
            'telemetry_bridge_node = comm_telemetry_node.telemetry_bridge_node:main',
        ],
    },
)
