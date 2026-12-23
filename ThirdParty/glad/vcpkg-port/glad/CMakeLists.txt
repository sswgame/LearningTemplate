# 생성한 gl.c 를 정적 라이브러리 glad::glad 로 설치합니다. KHR/khrplatform.h 는 egl-registry 포트의 것을 씁니다.
cmake_minimum_required(VERSION 3.21)
project(glad LANGUAGES C)

add_library(glad STATIC src/gl.c)
target_include_directories(glad PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>" "$<INSTALL_INTERFACE:include>")
target_link_libraries(glad PUBLIC ${CMAKE_DL_LIBS})

install(TARGETS glad EXPORT gladConfig)
install(DIRECTORY include/glad DESTINATION include)
install(EXPORT gladConfig NAMESPACE glad:: DESTINATION share/glad)
