# restrict outdated cmake versions
cmake_minimum_required(VERSION 3.16)

# set project name
set(PROJECT_NAME consume_installed_package)

#####################
# DO NOT EDIT BELOW #
#####################

# set project name
project(${PROJECT_NAME} LANGUAGES CXX)

# use C++ 2017
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# find netcom 1.0 or a later 1.x installed in a prefix of CMAKE_PREFIX_PATH
find_package(netcom 1.0 CONFIG REQUIRED)

# create consumer executable
add_executable(${PROJECT_NAME}
    main.cpp
)
target_link_libraries(${PROJECT_NAME} PRIVATE
    netcom::settings
    netcom::core
    netcom::message
    netcom::transport
    netcom::zeromq
)
