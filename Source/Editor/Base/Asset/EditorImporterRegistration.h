/**
 * @file EditorImporterRegistration.h
 * @brief 임포터 하나의 등록 줄입니다. 명령줄 임포트(`EditorAPI::importAssets`) · 핫 리로드 · 인스펙터의 임포트 설정이 이 목록 하나를 돕니다.
 * @details 언리얼이 `UFactory` 를 찾아 도는 것, 유니티가 `[ScriptedImporter]` 를 모으는 것과 같은 자리다. 임포터를 더하면 그 임포터의 `.cpp` 끝에 한 줄을 둔다 — 부르는 쪽에 종류별 분기를 두지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/FileWritePolicy.h"

#include "Editor/Base/EditorExtensionRegistration.h"

#include "Engine/Data/Reflection/InstancedStruct.h"

namespace sw
{
    class AssetPaths;
    struct AssetImportOverride;

    class AbsolutePath;
} // namespace sw

namespace sw::editor
{
    struct AssetImportSummary;
    struct AssetSourceBatch;
    struct ModelMaterialSlot;

    /**
     * @struct EditorImporterRegistration
     * @brief 임포터 하나입니다. id 는 명령줄 표(`EditorModuleHeadlessSession.cpp`)가 부르는 이름이자 임포트 요약 로그의 이름표입니다.
     * @details nullptr 을 둘 수 있는 칸은 그 임포터에 없는 기능이다(형식 변형은 원본 폴더가 없고, 머티리얼 슬롯은 모델만 든다).
     */
    struct EditorImporterRegistration : EditorExtensionRegistration
    {
        SW_EDITOR_EXTENSION_TYPE( "Importer" );

        /** @brief 원본 하나에 맞춘 임포트 규칙입니다(`_pfnResolveRule`). */
        struct ResolvedRule
        {
            InstancedStruct _rule{};     ///< 해석한 규칙 값. 규칙 파일을 읽지 못했으면 비어 있다
            string          _ruleName{}; ///< 맞은 폴더 규칙의 이름. 맞는 규칙이 없으면(기본값) 빈 글
            string          _error{};    ///< 해석 오류(영어 한 문장). 비면 없음
        };

        /** @brief 콘텐츠 트리의 원본 전부를 대조하거나 임포트해 @p inoutSummary 에 더합니다. 설정을 읽지 못해 시작하지 못하면 false 이고 까닭은 로그로 남긴다. */
        bool ( *_pfnImportAll )( const AssetPaths& assetPaths, WriteMode mode, AssetImportSummary& inoutSummary ){ nullptr };
        /** @brief 이 id 의 임포트에 이어서 돕니다(그 결과를 읽는다). nullptr 이면 제 id 로 부를 때만 돈다. 잇는 임포터가 여럿이면 `_order` 차례다. */
        const utf8* _pRunAfterID{ nullptr };
        /** @brief 원본 폴더 이름입니다("textures"). 같은 폴더를 두 임포터가 적지 않는다. 비면 원본 폴더로 찾지 않는다. */
        string_view _sourceFolder{};
        /** @brief 바뀐 원본만 임포트합니다(핫 리로드, 워커에서 불린다 — `AssetSourceBatchImporterFunction` 의 계약). */
        void ( *_pfnImportChanged )( AssetSourceBatch& batch ){ nullptr };
        /** @brief 원본 @p assetID 의 규칙에 서술의 예외 @p listOverride 를 얹어 해석합니다(인스펙터). nullptr 이면 고칠 임포트 설정이 없다. */
        ResolvedRule ( *_pfnResolveRule )( string_view assetID, const vector<AssetImportOverride>& listOverride ){ nullptr };
        /** @brief 원본의 머티리얼 슬롯 표를 모읍니다. */
        expected<vector<ModelMaterialSlot>> ( *_pfnCollectMaterialSlots )( const AbsolutePath& sourcePath ){ nullptr };
        /** @brief 리맵이 없는 슬롯을 손 머티리얼로 꺼냅니다. 꺼낸 슬롯 수입니다. */
        expected<uint32> ( *_pfnExtractMaterials )( const AbsolutePath& sourcePath ){ nullptr };

        /** @brief 원본 폴더 @p sourceFolder 의 임포터입니다. 없으면 nullptr 입니다. 모듈을 내리면 줄이 빠지므로 포인터를 들어 두지 않고 쓸 때마다 찾는다. */
        SW_EDITOR_API static const EditorImporterRegistration* findBySourceFolder( string_view sourceFolder );
    };
} // namespace sw::editor
