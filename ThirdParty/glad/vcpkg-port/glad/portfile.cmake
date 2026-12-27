vcpkg_check_linkage(ONLY_STATIC_LIBRARY)

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO Dav1dde/glad
    REF "v${VERSION}"
    SHA512 ec964d0080c9714803f0464492b237039d2bede805d21aa9e487f3bf910447fd6440eeca59f3795dc4d5dd3b3df35101714fa21ea19eb29f6a021864a2310acd
    HEAD_REF glad2
)

# 생성기가 쓰는 파이썬 패키지는 pip 대신 원본 아카이브를 SHA512 로 고정해 받는다(둘 다 순수 파이썬으로 돈다).
vcpkg_download_distfile(jinja_archive
    URLS "https://files.pythonhosted.org/packages/df/bf/f7da0350254c0ed7c72f3e33cef02e048281fec7ecec5f032d4aac52226b/jinja2-3.1.6.tar.gz"
    FILENAME "jinja2-3.1.6.tar.gz"
    SHA512 bddd5e142f1462426c57b2efafdfafdfc6b66de257668707940896feae71eabdf19e0b6e34ef49b965153baf9b1eb59bb5a97349bb287ea0921dd2a751e967ab
)
vcpkg_download_distfile(markupsafe_archive
    URLS "https://files.pythonhosted.org/packages/38/9b/e422a865e1d5d57d0e509b4e0bf1c1a70a7f6382c29a5aa428df994c8bc8/markupsafe-3.0.4.tar.gz"
    FILENAME "markupsafe-3.0.4.tar.gz"
    SHA512 032a791bdc82ddb8cb7a24ee767ae87bd996af2a7195c9272bff7affc0bb63ffe664f54c785335d917b2fa23f45c74fd3b41e51ed46c0eef7a44f005070311f1
)
vcpkg_extract_source_archive(jinja_path ARCHIVE "${jinja_archive}")
vcpkg_extract_source_archive(markupsafe_path ARCHIVE "${markupsafe_archive}")

vcpkg_find_acquire_program(PYTHON3)

set(generated_path "${CURRENT_BUILDTREES_DIR}/${TARGET_TRIPLET}-generated")
file(REMOVE_RECURSE "${generated_path}")

# --extensions " " 는 확장 없음이다(빼면 모든 확장). --reproducible 은 아카이브에 든 gl.xml 만 쓴다.
vcpkg_execute_required_process(
    COMMAND "${PYTHON3}" -I -B "${CMAKE_CURRENT_LIST_DIR}/run_glad.py"
        "${SOURCE_PATH}" "${jinja_path}/src" "${markupsafe_path}/src"
        --out-path "${generated_path}" --api gl:core=4.6 --extensions " " --reproducible
        c --loader
    WORKING_DIRECTORY "${SOURCE_PATH}"
    LOGNAME "generate-${TARGET_TRIPLET}"
)

file(COPY "${CMAKE_CURRENT_LIST_DIR}/CMakeLists.txt" DESTINATION "${generated_path}")

vcpkg_cmake_configure(SOURCE_PATH "${generated_path}")
vcpkg_cmake_install()
vcpkg_copy_pdbs()
vcpkg_cmake_config_fixup()

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include" "${CURRENT_PACKAGES_DIR}/debug/share")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
