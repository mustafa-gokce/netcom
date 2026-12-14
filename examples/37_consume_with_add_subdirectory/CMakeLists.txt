# restrict outdated cmake versions
cmake_minimum_required(VERSION 3.16)

# set project name
set(PROJECT_NAME consume_with_add_subdirectory)

# set the netcom checkout, a git submodule in dep/netcom of a project of its own
set(NETCOM_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/../..)

#####################
# DO NOT EDIT BELOW #
#####################

# set project name, C is the language of libsodium inside netcom
project(${PROJECT_NAME} LANGUAGES C CXX)

# use C++ 2017
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# add netcom without its tests and binaries
add_subdirectory(${NETCOM_DIRECTORY} ${CMAKE_CURRENT_BINARY_DIR}/netcom EXCLUDE_FROM_ALL)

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
