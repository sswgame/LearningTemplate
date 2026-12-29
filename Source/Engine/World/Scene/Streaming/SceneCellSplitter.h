/**
 * @file SceneCellSplitter.h
 * @brief 스트리밍하는 씬 문서(`SceneSettings::_bStreaming`)의 씬 오브젝트를 격자 셀로 나눕니다 — 소스 실행(`gv_sceneStreamSourceCells`) · 에디터 미리보기 · 쿠킹(DevTools `SceneCooker`)이 같은 나누기를 쓴다.
 * @details 언리얼 World Partition 의 런타임 해시 생성이 에디터 재생과 쿠킹에서 같은 함수인 자리다. 런타임이 소스 씬도 셀로 열어 엔진에 있고, 쿠커는 부르기만 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/World/Scene/Streaming/StreamingCellGrid.h"

namespace sw
{
    struct PrimitiveRenderFlags;
    struct SceneDocument;
    struct SceneEngineSubsystems;

    class Scene;
    class XMLNode;

    /** @brief 셀 하나의 미리보기 — 쿠킹이 그 셀에 실을 씬 오브젝트(열린 씬의 오브젝트 id)입니다. */
    struct StreamingCellPreviewCell
    {
        StreamingCellCoord _cell{};
        vector<uint64>     _listObjectID;
    };

    /** @brief 열린 씬을 쿠커처럼 셀로 나눠 본 결과입니다. id 는 모두 미리 본 씬의 런타임 오브젝트 id 입니다. */
    struct StreamingCellPreview
    {
        vector<StreamingCellPreviewCell> _listCell;           ///< z, x 오름차순(쿠킹본과 같다)
        vector<uint64>                   _listAlwaysLoadedID; ///< 기본 목록(늘 올라 있거나 자리가 없는 씬 오브젝트)
        vector<StreamingCellReference>   _listViolation;      ///< 셀을 넘는 참조. 비어 있지 않으면 쿠킹이 실패한다. 씬에 없는 쪽(되돌릴 수 없는 파일 id)은 0 이다

        /**
         * @brief 열린 씬 @p scene 을 쿠커처럼 셀로 나눠 본 결과를 그 씬의 오브젝트 id 로 채웁니다(에디터 Streaming Cells 창 · 개발 명령 `world.cells`).
         * @details 씬을 문서로 쓰고(`Scene::serializeToDocument`) `SceneCellSplitter::split` 로 나눈 뒤, 파일 id 를 씬의 런타임 id 로 되돌린다
         *          (`Scene::collectSavedIDMap`) — 쿠킹이 실패할 참조를 쿠킹 전에 그 오브젝트로 짚게.
         * @return 셀을 넘는 참조 말고 다른 이유로 나누지 못했으면(스트리밍하지 않는 씬 · 문서로 쓰지 못함 · 격자 · 프리팹) false 이고 오류를 남긴다.
         *         셀을 넘는 참조가 있으면 true 이고 `_listViolation` 이 찬다(셀 목록은 비어 있다).
         */
        [[nodiscard]] SW_API static bool rebuild( Scene& scene, StreamingCellPreview& outPreview );
    };

    /**
     * @struct SceneMeshTypeNames
     * @brief 씬 쿠킹(HLOD 대리 · 정적 메시 묶기 `SceneCooker::packStaticMeshes`)이 타입 표에서 이름으로 찾는 메시 형식 이름입니다.
     * @details 씬(5)은 메시(6)를 몰라 형식을 이름으로 찾는다. 이름을 한곳에 두어 메시 형식 이름을 바꾸면 두 쿠커가 함께 따라온다(언리얼 `FindObject<UClass>` 경로 상수 자리).
     */
    struct SceneMeshTypeNames
    {
        static constexpr const utf8* kMesh              = "MeshComponent";
        static constexpr const utf8* kInstancedMesh     = "InstancedMeshComponent";
        static constexpr const utf8* kInstanceTransform = "InstancedMeshTransform";
        static constexpr const utf8* kHLODMeshPart      = "HLODMeshPart";
    };

    /**
     * @struct SceneMeshKeys
     * @brief 씬 쿠킹이 메시 형식(`SceneMeshTypeNames`)에서 이름으로 찾고 XML 에 쓰는 칸 이름입니다.
     * @details 형식 이름과 같은 까닭(씬은 메시를 모른다)으로 글이다. 찾기와 쓰기가 같은 상수를 써 한쪽만 바뀌지 않고, 멤버 이름과 어긋나면 테스트(`StreamingHLODCookTest`)가 진다.
     */
    struct SceneMeshKeys
    {
        static constexpr const utf8* kMeshID        = "_meshID";
        static constexpr const utf8* kMaterialPath  = "_materialPath";
        static constexpr const utf8* kSectionName   = "_sectionName";
        static constexpr const utf8* kRenderFlags   = "_renderFlags";
        static constexpr const utf8* kStatic        = "_bStatic";     ///< `MeshComponent` 에만 있다
        static constexpr const utf8* kVisible       = "_bVisible";    ///< `MeshComponent` 에만 있다
        static constexpr const utf8* kCustomData0   = "_customData0"; ///< `MeshComponent` 에만 있다
        static constexpr const utf8* kCustomData1   = "_customData1"; ///< `MeshComponent` 에만 있다
        static constexpr const utf8* kLocalPosition = "_localPosition";
        static constexpr const utf8* kLocalRotation = "_localRotation";
        static constexpr const utf8* kLocalScale    = "_localScale";
        static constexpr const utf8* kInstanceList  = "_listInstance"; ///< `InstancedMeshComponent` 의 자리 목록
        static constexpr const utf8* kPartList      = "_listPart";     ///< `InstancedMeshComponent` 의 합칠 부품 목록
        static constexpr const utf8* kPosition      = "_position";     ///< `InstancedMeshTransform` · `HLODMeshPart`
        static constexpr const utf8* kRotation      = "_rotation";     ///< `InstancedMeshTransform` · `HLODMeshPart`
        static constexpr const utf8* kScale         = "_scale";        ///< `InstancedMeshTransform` · `HLODMeshPart`
    };

    /**
     * @struct SceneCellSplitter
     * @brief 파일 머리말 참고.
     */
    struct SceneCellSplitter
    {
        /**
         * @brief 스트리밍하는 씬의 씬 오브젝트를 격자로 셀에 나눕니다. 늘 올라 있는 씬 오브젝트는 `_listGameObjectNode` 에 남고 나머지는 `_listStreamingCell` 로 갑니다.
         * @details 문서를 한 번 지어 씬 오브젝트마다 자리(계층 루트의 primary 씬 컴포넌트) · 늘 올라 있음 · 다른 씬 오브젝트로의 참조(부착 · 핸들)를 읽는다.
         *          셀을 넘는 참조(`StreamingCellGrid::findCrossCellReferences`)나 프리팹을 찾지 못한 씬 오브젝트가 있으면 씬 오브젝트마다 오류를 남기고 false 이며 문서는 그대로다.
         *          스트리밍하지 않는 문서면 아무것도 하지 않고 true 입니다.
         * @param pOutListViolation 주면 셀을 넘는 참조를 파일 id 로 채웁니다(먼저 비운다). 다른 이유로 실패하면 빈 채로 false 다.
         */
        [[nodiscard]] SW_API static bool split( const SceneEngineSubsystems& services, SceneDocument& inoutDoc, string_view sceneName,
                                                vector<StreamingCellReference>* pOutListViolation = nullptr );
        /**
         * @brief 쿠커가 만든 메시 컴포넌트 노드 @p component 에 원본의 패스 · 레이어 값 @p renderFlags 를 `_renderFlags` 자식으로 씁니다.
         * @details HLOD 대리와 정적 메시 묶기(`SceneCooker::packStaticMeshes`)가 같은 함수로 쓴다. 원본 값을 버리면 그림자를 끈 메시가 합쳐진 뒤 그림자를 드리운다.
         */
        SW_API static void appendRenderFlags( const XMLNode& component, const PrimitiveRenderFlags& renderFlags );
    };
} // namespace sw
