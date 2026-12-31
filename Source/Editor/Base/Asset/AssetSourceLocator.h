/**
 * @file AssetSourceLocator.h
 * @brief 임포터가 원본의 바이트를 어디서 읽는지 정하는 창구 하나입니다 — 서술(`.meta`) 곁의 파일이거나, 원본을 저장소 밖에 둔 내용 주소 저장소(`AssetSourceAddress`)의 파일.
 * @details 원본의 이름 · 규칙 · 결과 자리는 늘 콘텐츠 트리의 경로(`raw/<x>/models/a.glb`)로 정하고, 바이트만 여기서 푼 자리에서 읽는다 — 언리얼 Virtual Assets 가 패키지는 두고
 *          페이로드만 내용 해시로 찾는 것과 같다. 저장소 배치는 Git LFS 의 `objects` 와 같다(`<뿌리>/<앞 두 자>/<다음 두 자>/<SHA-256>`) — LFS 저장소를 그대로 원본 저장소로 쓸 수 있다.
 *          원본은 이름을 그대로 둔 채 내용만 압축해 둘 수 있다(`compressSources`, 머리는 `CompressionStream`). 여기서 읽을 때 메모리에서 풀므로 임포터는 압축을 모르고, 압축본과 날 파일이 섞여도 된다.
 *          내용이 주소와 맞는지는 저장소에 넣고 받는 도구가 본다(Git LFS 의 clean · smudge 와 같다). 로컬 저장소에 없으면 임포트 오류다 — 다른 원본이나 빈 결과로 대신하지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/FileWritePolicy.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/System/Config/ConfigFileID.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw::editor
{
    struct AssetImportSummary;

    /**
     * @struct AssetSourceStoreConfig
     * @brief 원본 저장소의 자리와 원본 압축의 대상입니다 — `_root`(`<프로젝트>/build/State` 아래 — 받은 원본은 지우면 다시 받아야 하는 상태다) 또는 `_rootEnvironment`(절대 경로를 담은 환경 변수) 중 정확히 하나를 적는다.
     */
    REFLECT()
    struct AssetSourceStoreConfig
    {
        REFLECT_BODY();

        static constexpr ConfigFileID<AssetSourceStoreConfig> kConfigFile{ kDevConfigFile, "_sourceStore" };

        PROPERTY( Required )
        string _root;
        PROPERTY( Required )
        string _rootEnvironment;
        /** @brief `compressSources` 가 압축하는 원본 확장자입니다(점 포함). 형식이 스스로 압축된 것(png · jpg · ogg)과 diff 로 읽는 글(gltf)은 적지 않는다. */
        PROPERTY( Required )
        vector<string> _listCompressedExtension;
        /** @brief 원본 압축의 Zstd 레벨입니다. 한 번 쓰고 여러 번 읽어 압축이 느린 높은 값을 쓴다(푸는 시간은 레벨과 거의 무관하다). */
        PROPERTY( Required )
        int32 _compressionLevel{ 0 };

        /** @brief 자리를 하나만 적었는지(둘 다 적으면 어느 쪽이 이기는지가 숨은 규칙이 된다 — DDC 층과 같은 규칙)와 압축 확장자 · 레벨이 쓸 수 있는 값인지 봅니다. */
        void validate( ValidationContext& context ) const;
    };

    /**
     * @struct AssetSourceLocator
     * @brief 원본 자리를 푸는 창구입니다. 상태가 없어 워커에서 불러도 된다. 파일 머리말 참고.
     */
    REFLECT( DevReflect )
    struct AssetSourceLocator
    {
        REFLECT_BODY( DevReflect );
        /**
         * @brief 원본 @p sourcePath(디스크 경로)의 바이트가 있는 파일입니다 — 그 자리에 있으면 그 파일(설정을 읽지 않는다), 없고 서술이 저장소 주소를 적었으면 설정한 저장소의 파일.
         * @return 원본도 저장소 주소도 없거나, 저장소 설정이 틀렸거나, 로컬 저장소에 그 내용이 없으면 까닭입니다.
         */
        [[nodiscard]] static expected<DiskPath> resolve( const DiskPath& sourcePath );
        /** @brief 원본 @p sourcePath 의 바이트를 읽습니다(`resolve`). 압축해 둔 원본이면 푼 바이트이고 깨졌으면 오류를 남기고 false 입니다. 자리를 풀지 못했거나 읽지 못했거나 비었으면 false 입니다 — 저장소 주소를 풀지 못한 까닭은 오류로 남기고, 없는 파일은 부르는 쪽이 알린다. */
        [[nodiscard]] static bool readBytes( const DiskPath& sourcePath, vector<uint8>& outBytes );

        /**
         * @brief `readBytes` 가 읽을 바이트의 해시입니다(`AssetImportPipeline::computeFileHash`, 압축해 둔 원본은 푼 바이트로 재서 압축 전과 같다) — 바뀌지 않은 원본은 읽지 않는다. 풀지 못했거나 읽지 못했거나 비었으면 0 이고 로그는 `readBytes` 와 같다.
         * @details 0 은 "이 원본을 쓸 수 없음" 이다. 원본 해시를 짓는 쪽은 0 을 받으면 자기 해시도 0(읽지 못함)으로 돌려 일괄 임포트가 문제로 알리게 한다.
         */
        [[nodiscard]] static uint64 computeHash( const DiskPath& sourcePath );

        /** @brief @p folder(하위까지)에서 파일은 없고 서술이 저장소 주소를 적은 원본의 디스크 경로를 @p inoutListSourcePath(그 폴더에서 찾은 파일들) 끝에 더합니다 — 원본을 훑는 쪽이 파일 목록에 더한다. */
        static void collectStoredSources( const AbsolutePath& folder, vector<AbsolutePath>& inoutListSourcePath );

        /**
         * @brief 콘텐츠 루트 @p contentRoot 의 원본(`<도메인>/raw/`) 가운데 설정한 확장자의 파일을 제자리에서 압축합니다(`App --compress-sources`). CheckOnly 면 쓰지 않고 압축할 파일을 문제로 알립니다.
         * @details 이미 압축했거나 압축해도 작아지지 않는 파일은 그대로 둔다. 쓰기 전에 되풀어 원래 바이트와 견준다. 저장소 밖 원본(내용 주소)은 건드리지 않는다.
         * @return 설정을 읽지 못해 시작하지 못하면 false 입니다(까닭은 로그).
         */
        [[nodiscard]] static bool compressSources( const AbsolutePath& contentRoot, WriteMode mode, AssetImportSummary& inoutSummary );

    private:
        /** @brief `resolve` 를 저장소 뿌리 @p storeRoot 로 합니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static expected<DiskPath> resolveInStore( const DiskPath& sourcePath, const AbsolutePath& storeRoot );
        /** @brief 설정(`AssetSourceStoreConfig`)의 저장소 뿌리입니다. 설정이 없거나 틀렸거나 환경 변수가 비었으면 까닭입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static expected<AbsolutePath> loadStoreRoot();
    };
} // namespace sw::editor
