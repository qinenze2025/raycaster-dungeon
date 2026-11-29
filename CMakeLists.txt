cmake_minimum_required(VERSION 3.13)
project(dungeon_raycaster C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(MSVC)
    add_compile_options(/W4)
else()
    add_compile_options(-Wall -Wextra -pedantic)
endif()

set(CORE_SRC
    src/render.c
    src/world.c
    src/level.c
    src/tex.c
    src/fb.c
)

# 图形界面版（Windows 子系统，不弹控制台）
add_executable(dungeon WIN32 src/gui.c ${CORE_SRC})
target_link_libraries(dungeon gdi32 user32 shell32 m)
