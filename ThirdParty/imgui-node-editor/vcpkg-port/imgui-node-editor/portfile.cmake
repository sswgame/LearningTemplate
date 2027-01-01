vcpkg_check_linkage(ONLY_STATIC_LIBRARY)

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO thedmd/imgui-node-editor
    REF v${VERSION}
    SHA512 56b60b0c9da2baed32ef0fdb16ba6542d07f629c6880b85a3a717e6389c170612b3933aae2fb36c9739d0f66b6538ebd4c190ce1478fe353faaf48112fd88639
    HEAD_REF master
    PATCHES
        fit-without-zoom-in.patch # 프로젝트 오버레이: 내용 맞추기가 작은 그래프를 1:1 위로 확대하지 않게(언리얼 · 유니티 그래프의 "맞추기"와 같다)
        navigate-to-rect.patch # 프로젝트 오버레이: 캔버스 사각형으로 보기를 옮긴다(미니맵 누르기 — 언리얼 · Godot 미니맵의 끌어 옮기기)
        get-group-size.patch # 프로젝트 오버레이: 그룹(주석 상자) 영역 크기를 읽는다 — 사용자가 늘인 주석 상자를 애셋에 저장한다(SetGroupSize 의 짝)
        include-exception.patch # 프로젝트 오버레이: std::terminate 의 헤더를 직접 포함한다 — emsdk 7 의 libc++ 는 다른 헤더를 거쳐 들어오지 않는다
)

file(COPY "${CMAKE_CURRENT_LIST_DIR}/CMakeLists.txt" DESTINATION "${SOURCE_PATH}")
file(REMOVE_RECURSE "${SOURCE_PATH}/external/imgui")

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS_DEBUG
        -DIMGUI_NODE_EDITOR_SKIP_HEADERS=ON
)

vcpkg_cmake_install()

vcpkg_copy_pdbs()
vcpkg_cmake_config_fixup(PACKAGE_NAME unofficial-${PORT} CONFIG_PATH share/unofficial-${PORT})

vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
