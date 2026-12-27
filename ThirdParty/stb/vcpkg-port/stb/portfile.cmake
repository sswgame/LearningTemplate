# vcpkg 기준선의 stb 포트(2026-08-02 커밋)에서 커밋 · SHA512 를 바꾸고 stb_vorbis 패치 하나를 더했다. stb 는 릴리스 태그가 없고 헤더마다 판이 있다 — 그 뒤 master 에
# stb_vorbis 1.23 ~ 1.25(헤더 오류 경로의 누수 · 넘침 수정) · stb_image 2.31 ~ 2.34 가 들어왔다.
# 패치의 두 고침:
#   - 1.25 는 granule 이 2^50 이상인 페이지를 거절하는데, 끝나는 패킷이 없는 페이지의 정상 값 -1 까지 막아 주석이 큰(앨범 표지 등) .ogg 를 열지 못한다. 상류에 아직 없다.
#   - 쓰는 항목이 0 인 sparse 코드북에서 NULL 을 읽어 죽는다(상류 이슈 2073). 상류 dev 커밋 a641b1ea32 그대로다.
# 기준선의 stb 에 두 고침이 모두 들어오면 이 폴더를 지운다.
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO nothings/stb
    REF 21866938dc8288aec83f31bb02e655a0d3847cd7 # committed on 2026-12-11
    SHA512 d195ba8ddb6cc4ee9b56339c56490c2d3a3975d2e09f325f838b333224030d1cf8a2b98285ecc97b14b5c4a3360c0627244e364463efd13286ef49b652cbf06e
    HEAD_REF master
    PATCHES
        vorbis-large-comment-and-empty-codebook.patch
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
