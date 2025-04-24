# Minimum CMake version required
cmake_minimum_required(VERSION 3.10)

# Project Name and Language
project(X11Minimap C)

# Set C Standard (Optional, but good practice)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# Find the X11 package provided by CMake
# This finds headers and libraries (like Xlib, Xutil)
find_package(X11 REQUIRED)

# Add compiler warnings (Optional, but recommended)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# Define the executable target
add_executable(x11minimap x11minimap.c)

# Link the executable against the found X11 libraries
# ${X11_LIBRARIES} usually includes libX11, libXext etc. as needed by the module
target_link_libraries(x11minimap PRIVATE ${X11_LIBRARIES})

# Ensure the X11 include directories are used (usually handled by find_package)
# target_include_directories(x11minimap PRIVATE ${X11_INCLUDE_DIR}) # Often not needed if target_link_libraries works

# Installation (Optional)
# Defines where 'make install' (or equivalent) will place the executable
install(TARGETS x11minimap DESTINATION bin)

# Message to user
message(STATUS "Found X11 includes: ${X11_INCLUDE_DIR}")
message(STATUS "Found X11 libraries: ${X11_LIBRARIES}")

