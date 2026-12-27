# ==============================================================================
# @file ThirdParty/acl/vcpkg-port/nfrechette-rtm/portfile.cmake
# @brief Realtime Math(헤더만) — ACL 이 include 하는 수학 라이브러리. vcpkg 내장 포트가 없어 오버레이로 둔다.
#        ACL 2.2 와 같은 2.x 판의 최신 v2.4.0 을 쓴다.
# ==============================================================================

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO nfrechette/rtm
    REF v2.4.0
    SHA512 574a396612ecca3e9a4dac93b94460360c7f25de4c57bf7a0872f4f4e743d74d5138d4fbc0248a2adc3d6f12ee49f24573cdd118a492e4ef8af0af7d55669b88
    HEAD_REF develop
)

file(INSTALL "${SOURCE_PATH}/includes/rtm" DESTINATION "${CURRENT_PACKAGES_DIR}/include")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
