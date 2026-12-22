/**
 * @file ImportedAssetStore.h
 * @brief 임포트 결과를 내용 해시로 한 벌만 두는 공유 저장소(`Content/<도메인>/<형식 폴더>/imported/<키>.<확장자>`)입니다. 담는 것은 클립(animation) · 머티리얼(materials) · 스켈레톤(rigs)이다.
 * @details 임포트 결과는 사람이 차이를 적을 수 없으므로 내용으로 합친다(언리얼 Derived Data Cache · 유니티 Library 의 내용 키와 같다). 키는 결과 바이트에 그 결과를 만든 설정을 섞은 값이다 —
 *          설정이 다르면 지금 바이트가 같아도 다른 결과다. 저장소는 도메인마다 하나다. 도메인을 넘어 합치지 않는다 — 임포트는 자기 도메인(곧 자기 팩)에만 쓴다(규칙: docs/agents/FolderLayout.md "콘텐츠").
 *          원본 하나의 임포트는 자기 결과 자리에만 쓴다는 `IRawAssetImporter` 규칙의 유일한 예외다. 이름이 내용에서 나오므로 두 원본이 같은 자리를 쓰면 바이트도 같고, 쓰기는 임시 파일에 다 쓴 뒤 바꿔 끼운다(잠그지 않는다).
 */
#pragma once
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

namespace sw
{
    class AssetPaths;

    struct AssetImportOverride;
} // namespace sw

namespace sw::editor
{
    /**
     * @struct ImportedAssetStore
     * @brief 공유 저장소의 키 · 경로 · 쓰기 · 참조 찾기 · 안 쓰는 파일 지우기입니다.
     */
    struct ImportedAssetStore
    {
        /**
         * @brief 저장소 폴더 이름입니다. 도메인의 형식 폴더 바로 아래라 다른 임포트 결과와 함께 커밋되고 쿠킹된다. 원본이 없어 정체성이 없다(`AssetIdentity.json` 의 건너뛰는 패턴).
         * @details 이 이름의 경로 마디는 어느 폴더에도 쓰지 않는다 — `isStoreID` 가 마디 하나만 보고 저장소로 읽고, 정체성 건너뛰기와 안 쓰는 파일 지우기가 그 아래를 손 에셋과 가르지 못한다.
         *          텍스처 내용 주소 원본의 `extracted`(`TextureImportConfig`)와 다른 이름이라야 꺼낸 이미지의 산출물(`<x>/textures/extracted/…`)을 저장소 참조로 읽지 않는다.
         *          원본 트리의 `<도메인>/<형식 폴더>/imported` 자리는 이 자리와 겹치므로 두지 않는다.
         */
        static constexpr string_view kStoreFolderName = "imported";
        /** @brief 저장소가 있는 형식 폴더입니다(`<도메인>/<형식 폴더>/imported`). `makeStorePath` 의 kind 는 이 가운데 하나다. */
        static constexpr string_view kArrStoreKind[] = { "animation", "materials", "rigs" };

        /** @brief 결과 바이트와 설정 글로 키(소문자 16 자리 16 진수)를 만듭니다. 설정 글이 다르면 다른 키이고, 설정 글이 비면 바이트의 `Hash::compute` 값 그대로입니다(커밋한 내용 주소 원본의 이름). */
        [[nodiscard]] static string makeKey( const void* pBytes, size_t byteCount, string_view paramsText );

        /**
         * @brief 콘텐츠 루트 @p contentRoot 기준 모델 원본 @p sourcePath 의 결과 쪽 도메인 폴더입니다(`Content_Raw/<x>/models/<y>` → `Content/<x>`).
         * @details 모델 원본 폴더 아래가 아니면 빈 경로입니다. 임포트는 자기 도메인(팩)의 저장소에만 쓴다.
         */
        [[nodiscard]] static AbsolutePath findDomainFolder( const AbsolutePath& contentRoot, const AbsolutePath& sourcePath );
        /** @brief 에셋 id @p assetID 가 공유 저장소 파일(`…/imported/…`, 원본 트리 밖)이면 true 입니다. 지우지 않고 `writeIfAbsent` 로만 쓰는 파일이다. */
        [[nodiscard]] static bool isStoreID( string_view assetID );

        /**
         * @brief 임포트 결과 글 @p text 를 @p diskPath 에 씁니다(부모 폴더를 만든다). 실패하면 false 입니다 — 쓰기 실패 오류는 부르는 쪽이 자기 결과 이름으로 남긴다.
         * @details 결과에는 곁 `.meta` 를 쓰지 않는다 — 결과의 GUID 는 원본 GUID 와 결과 이름에서 나오고(`AssetGUID::fromName`), 색인이 산출물마다 줄을 적는다(`AssetDatabase::build`).
         *          글에 적으면 원본을 옮길 때 글의 GUID 와 색인의 GUID 가 갈린다(유니티 Library · Godot `.godot/imported` 의 산출물도 자기 정체성이 없다).
         */
        [[nodiscard]] static bool writeResultText( const AbsolutePath& diskPath, string_view text );

        /** @brief 저장소 파일 경로입니다(`<도메인 폴더>/<kind>/imported/<key><extension>`). */
        [[nodiscard]] static AbsolutePath makeStorePath( const AbsolutePath& domainFolder, string_view kind, string_view key, string_view extension );

        /**
         * @brief 저장소 파일을 씁니다. 이미 있으면 바이트가 같은지만 봅니다(병렬 임포트가 같은 키를 동시에 써도 한 벌이다).
         * @return 쓰기에 실패했거나 같은 이름의 파일 바이트가 다르면(해시 충돌 · 손댄 파일) 오류를 남기고 false 입니다 — 다른 모델이 쓰는 파일을 덮어쓰지 않는다.
         */
        [[nodiscard]] static bool writeIfAbsent( const AbsolutePath& storePath, const void* pBytes, size_t byteCount );

        /**
         * @brief 원본 폴더의 내용 주소 파일(`Content_Raw/<x>/textures/extracted/…`, 커밋한다)을 쓰고 곁의 `.meta` 가 없으면 함께 씁니다(`writeIfAbsent` 와 같은 쓰기 규칙).
         * @details 정체성은 에셋 id 의 이름 GUID(`AssetGUID::fromName`)다 — 경로가 곧 내용이라 두 사람이 같은 모델을 따로 임포트해도 같은 `.meta` 가 생긴다(무작위면 더하기 · 더하기 충돌).
         *          새 `.meta` 에는 임포트 예외 @p listOverride 를 적는다(꺼낸 이미지의 쓰임 `kind` — 텍스처 임포트는 선언 없는 원본을 거절한다).
         *          있던 `.meta` 는 그대로 둔다. 콘텐츠 트리 밖(테스트 폴더)은 정체성이 없다.
         */
        [[nodiscard]] static bool writeSourceIfAbsent( const AssetPaths& assetPaths, const AbsolutePath& sourcePath, const void* pBytes, size_t byteCount,
                                                       const vector<AssetImportOverride>& listOverride );

        /** @brief 글 @p text 에서 저장소를 가리키는 에셋 id(따옴표 안의 글 가운데 `isStoreID` 인 것)를 모두 찾아 @p outListPath 에 더합니다. */
        static void collectReferences( string_view text, vector<string>& outListPath );

        /** @brief 저장소 경로를 가리킬 수 있는 임포트 결과인지 봅니다(`.material` · `.animset.xml` · `.prefab.xml` · `.skeleton.xml`). */
        [[nodiscard]] static bool isReferrer( string_view path );

        /**
         * @brief @p importedPath(산출물 디스크 경로)의 글 @p text 가 가리키는 저장소 파일이 모두 있고, 그 가운데 공유 머티리얼이 가리키는 꺼낸 이미지 원본
         *        (`Content_Raw/<x>/textures/extracted/…`, 이 임포트가 쓴다)도 모두 있으면 true 입니다(`IRawAssetImporter::hasAllOutputs`).
         * @details 결과 목록은 있는 파일만 담아 지워진 공유 파일은 조용히 빠진다. false 면 결과 해시가 0 이라, DDC 항목(이미지가 없다)으로 되살려도 다시 임포트한다.
         *          빠진 것을 해시에 섞기만 하면 스탬프가 그 상태로 맞아 머티리얼이 없는 DDS 를 가리킨 채 남고 쿠킹이 진다.
         */
        [[nodiscard]] static bool hasReferencedOutputs( const AbsolutePath& importedPath, string_view text );
        /** @brief @p importedPath 의 글 @p text 가 가리키는 저장소 파일의 디스크 경로를 정렬해 @p outListPath 에 더합니다(풀지 못한 참조는 뺀다). */
        static void collectReferencedFiles( const AbsolutePath& importedPath, string_view text, vector<AbsolutePath>& outListPath );

        /**
         * @brief 콘텐츠 뿌리 @p contentRoot 에서 도메인(`engine` · `common` · `game/<팩>`)과 게임 팩의 소유자 폴더(`game/<팩>/<미니게임>`) 가운데 저장소가 있는 폴더를
         *        @p inoutListDomainFolder 에 겹치지 않게 더합니다.
         * @details 모델 원본이 모두 사라진 도메인의 저장소도 거두려고 원본이 아니라 폴더로 찾는다. 게임 팩 · 소유자 폴더 목록을 다 읽지 못하면 false 입니다(읽은 만큼은 더한다).
         */
        [[nodiscard]] static bool collectDomainFolders( const AbsolutePath& contentRoot, vector<AbsolutePath>& inoutListDomainFolder );

        /**
         * @brief @p listDomainFolder(도메인 폴더 — `findDomainFolder`)의 저장소에서 같은 도메인의 임포트 결과가 가리키지 않는 파일을 지웁니다(원본을 고치면 옛 키의 파일이 남는다).
         * @details 임포트가 끝난 뒤 직렬로 부른다(전체 임포트 `ModelImporter::importAllModels` · 범위 임포트 `ModelImporter::importChangedSources`). 참조는 도메인의 결과 글을 모두 읽어
         *          찾으므로 범위 임포트도 범위 밖 원본의 참조를 지우지 않는다.
         * @return 지운 파일 수입니다.
         */
        static uint32 removeUnreferenced( const vector<AbsolutePath>& listDomainFolder, vector<string>& inoutListProblem );
    };
} // namespace sw::editor
