# vcpkg 기준선의 stb 포트(2026-08-02 커밋)에서 커밋과 SHA512 만 바꿨다. stb 는 릴리스 태그가 없고 헤더마다 판이 있다 — 그 뒤 master 에
# stb_vorbis 1.23 ~ 1.25(헤더 오류 경로의 누수 · 넘침 수정) · stb_image 2.31 ~ 2.34 가 들어왔다. 기준선이 이 커밋 이후를 가리키면 이 폴더를 지운다.
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO nothings/stb
    REF 21866938dc8288aec83f31bb02e655a0d3847cd7 # committed on 2026-12-11
    SHA512 d195ba8ddb6cc4ee9b56339c56490c2d3a3975d2e09f325f838b333224030d1cf8a2b98285ecc97b14b5c4a3360c0627244e364463efd13286ef49b652cbf06e
    HEAD_REF master
)

file(GLOB HEADER_FILES "${SOURCE_PATH}/*.h" "${SOURCE_PATH}/stb_vorbis.c")
file(COPY ${HEADER_FILES} DESTINATION "${CURRENT_PACKAGES_DIR}/include")

file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/FindStb.cmake" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/vcpkg-cmake-wrapper.cmake" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")

# See https://github.com/nothings/stb/issues/2008
vcpkg_install_copyright(
    COMMENT "stb libraries are single files and licensed individually, please refer comments in each individual file for licensing."
    FILE_LIST "${SOURCE_PATH}/LICENSE"
)
