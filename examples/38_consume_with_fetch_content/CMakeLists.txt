# restrict outdated cmake versions
cmake_minimum_required(VERSION 3.16)

# set project name
set(PROJECT_NAME consume_with_fetch_content)

# set the repository and the release tag of netcom
set(NETCOM_GIT_REPOSITORY https://github.com/mustafa-gokce/netcom.git)
set(NETCOM_GIT_TAG v1.0.0)

#####################
# DO NOT EDIT BELOW #
#####################

# set project name, C is the language of libsodium inside netcom
project(${PROJECT_NAME} LANGUAGES C CXX)

# use C++ 2017
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# fetch netcom at its tag with the submodules of its libraries, Catch2 and SQLite are for its own tests and studies
include(FetchContent)
FetchContent_Declare(netcom
    GIT_REPOSITORY ${NETCOM_GIT_REPOSITORY}
    GIT_TAG ${NETCOM_GIT_TAG}
    GIT_SHALLOW ON
    GIT_SUBMODULES "dep/libsodium-cmake;dep/libzmq;dep/cppzmq;dep/msgpack-c"
)
FetchContent_MakeAvailable(netcom)

# create consumer executable
add_executable(${PROJECT_NAME}
    main.cpp
)
target_link_libraries(${PROJECT_NAME} PRIVATE
    netcom::settings
    netcom::core
    netcom::message
    netcom::transport
    netcom::security
    netcom::zeromq
)
