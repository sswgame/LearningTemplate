# ==============================================================================
# @file ThirdParty/acl/vcpkg-port/nfrechette-acl/portfile.cmake
# @brief Animation Compression Library(헤더만). vcpkg 의 내장 `acl` 은 이름만 같은 POSIX 접근 제어 목록 라이브러리라
#        다른 이름의 오버레이로 둔다(내장 `acl` 을 가리면 그것에 기대는 리눅스 포트가 깨진다).
# ==============================================================================

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO nfrechette/acl
    REF v2.2.0
    SHA512 5504422a652e22d744350a5f7029ba66c3ccb7687c29733800448ba173ee062bcecd473bf4d5a626e09856c8a8b83eb72ce3f9e8b74e903fe47403127761566b
    HEAD_REF develop
)

file(INSTALL "${SOURCE_PATH}/includes/acl" DESTINATION "${CURRENT_PACKAGES_DIR}/include")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
