/**
 * @file MeshPreviewViewModel.h
 * @brief 메시 미리보기 창의 모델 — 미리보기 씬의 메시 오브젝트 놓기 · 지금 문서 걸기, 읽힌 뒤 한 번 카메라를 맞출 경계 구, 고른 LOD(씬 단위 고정). ImGui 를 모릅니다.
 * @details 패널(`MeshPreviewPanel`)은 미리보기 씬 · 뷰포트를 쥐고(`EditorPreviewPanel`) LOD 표를 그리기만 한다 — VFX · 래그돌 미리보기 `Model/` 과 같은 선이다
 *          (언리얼 Static Mesh 에디터의 툴킷 상태와 뷰포트가 나뉜 것과 같다). 씬은 패널이 넘긴다(모델은 씬을 갖지 않는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Common/Workspace/Asset/EditorDocumentModel.h"

#include "Foundation/Object/GameObjectHandle.h"

namespace sw
{
    class MeshComponent;
    class Scene;
} // namespace sw

namespace sw::editor
{
    /** @brief LOD 표의 한 줄(LOD 1 부터)입니다(값만). */
    struct MeshPreviewLODRow
    {
        uint32  _vertexCount{ 0 };
        uint32  _triangleCount{ 0 };
        float32 _error{ 0.0f }; ///< 단계의 단순화 오차(메시 공간 단위, `MeshLOD::_error`)
    };

    /** @brief 미리보기 메시의 LOD 표 값입니다. 포인터 · 참조를 두지 않는다(MVVM 계약 — 창은 이 값만 그린다). */
    struct MeshPreviewLODState
    {
        vector<MeshPreviewLODRow> _listLOD; ///< LOD 1 부터
        uint32                    _lodCount{ 0 };
        uint32                    _drawnLOD{ 0 };           ///< 지금 그리는 단계
        uint32                    _vertexCount{ 0 };        ///< LOD 0 정점 수
        uint32                    _triangleCount{ 0 };      ///< LOD 0 삼각형 수
        uint8                     _bHasSubject{ SW_FALSE }; ///< 미리보기 씬에 메시 오브젝트가 있다
        uint8                     _bMeshRead{ SW_FALSE };   ///< 메시를 읽었다
        uint8                     _bLoading{ SW_FALSE };    ///< 메시를 읽는 중이다
    };

    /**
     * @class MeshPreviewViewModel
     * @brief 메시 미리보기 창의 상태와 명령입니다. 파일 머리말 참고.
     * @details 문서 읽기는 기반의 `loadDocument( path )` 다. 메시는 컴포넌트가 비동기로 읽으므로 읽기 단계는 늘 넘겨받고(새 값은 쓰지 않는다),
     *          다음 `syncSubject` 가 메시를 다시 걸고 카메라를 다시 맞춘다.
     */
    class MeshPreviewViewModel : public EditorDocumentModel<string>
    {
    public:
        /// @brief "Auto"(화면 크기로 고른다)를 뜻하는 고른 단계 값입니다.
        static constexpr int32 kAutoLOD = -1;

        MeshPreviewViewModel();

        /** @brief 새 미리보기 씬 @p scene 에 메시 오브젝트 하나(`PreviewSubject`)를 스폰합니다. 메시 경로는 `syncSubject` 가 건다. */
        void populateScene( Scene& scene );
        /** @brief 다음 `syncSubject` 가 메시를 다시 걸게 합니다(다시 임포트한 메시 Reload). */
        void requestResync() { _previewMeshPath.clear(); }
        /**
         * @brief @p pScene 의 메시가 @p assetPath 를 그리게 하고(경로가 바뀌었을 때만), 메시가 읽혔으면 한 번 카메라를 맞출 경계 구를 냅니다.
         * @details 문서를 읽지 못했으면 부르는 쪽이 부르지 않는다. 메시를 읽지 못했으면 상태 줄에 남긴다.
         * @return 이번에 카메라를 맞춰야 하면 true 이고 @p outCenter · @p outRadius 에 경계 구(여유 포함)를 씁니다.
         */
        [[nodiscard]] bool syncSubject( Scene* pScene, string_view assetPath, float3& outCenter, float32& outRadius );
        /** @brief 고른 LOD 를 @p pScene 의 LOD 시스템에 고정합니다(Auto 면 화면 크기로 고른다). */
        void applyLODChoice( Scene* pScene ) const;
        /** @brief @p pScene 의 메시 컴포넌트입니다. 씬이 없으면 nullptr 입니다(이 호출 안에서만 씁니다). */
        [[nodiscard]] MeshComponent* findSubject( Scene* pScene ) const;
        /** @brief 미리보기 씬 @p pScene 의 메시 LOD 표 값을 모읍니다(@p outState 를 비우고 채운다). */
        void gatherLOD( Scene* pScene, MeshPreviewLODState& outState ) const;

        /** @brief 라디오 단추가 직접 고치는 고른 LOD 단계입니다(`kAutoLOD` = 화면 크기로 고른다). */
        int32& editLODChoice() { return _lodChoice; }

    private:
        ToolAssetLoadResult readDocument( string_view path, string& outStaged, string& outStatus ) const override;
        void                applyDocument( string_view path, string&& staged, ToolAssetLoadResult result ) noexcept override;

    private:
        GameObjectHandle _subject;         ///< `populateScene` 이 놓은 오브젝트(이름으로 다시 찾지 않는다)
        string           _previewMeshPath; ///< 미리보기 메시에 건 경로(비면 다음 `syncSubject` 가 다시 건다)
        int32            _lodChoice;       ///< 고른 LOD 단계(-1 = Auto, 화면 크기로 고른다)
        uint8            _bFramed : 1;     ///< 읽힌 메시로 카메라를 한 번 맞췄다
    };
} // namespace sw::editor
