/**
 * @file PairedAnimationPanel.h
 * @brief 페어드 애니메이션(`*.pairedanim.xml`) 편집 창입니다 — 미리보기 씬에 역할마다 프리팹을 놓고 한 시계로 스크럽하며, 정렬 오프셋을 기즈모로 옮기고,
 *        공유 알림의 시각 · 역할을 고칩니다.
 * @details 데이터 편집은 모두 `PairedAnimationEditModel` 이 하고 이 창은 그리기와 미리보기 씬 동기화만 한다. 저장은 모델이 규칙(런타임 검사)을 통과할 때만 된다.
 *          - 미리보기 배치: 앵커는 원점 · 요 0 이다. 정렬 역할(`snap` · `warp`)은 정렬 목표(`computeRoleTarget`)에, 정렬하지 않는 역할(부착 프롭)은 원점에 놓는다.
 *            미리보기는 부착을 하지 않는다 — 활 같은 프롭은 런타임에 손 소켓에 붙는다.
 *          - 스크럽: 역할 오브젝트의 애니메이터를 재생 속도 0 으로 두고, 단계마다 역할 클립(반복 없음)을 `seekCurrentTime` 으로 옮기거나(재생 중),
 *            종료 상태를 재생한다(나감). 시각 계산은 세션과 같은 규칙이다(모델).
 *          - 오프셋 기즈모: 창 선택에 놓인 정렬 역할 오브젝트를 기즈모로 옮기면, 다음 그리기에서 그 자리를 앵커 기준 오프셋 · 요로 바꿔 모델에 넣는다(끌기 한 번이 되돌리기 한 단계).
 *          - 역할 프리팹 경로는 이 창의 미리보기 설정이라 에셋에 저장하지 않는다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/fixed_string.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPreviewPanel.h"
#include "Editor/Common/Widgets/Model/EditorTimelineState.h"
#include "Editor/Viewport/EditorPreviewGizmo.h"

#include "GameFramework/Plugin/Editor/CharacterEditor/Model/PairedAnimationEditModel.h"
#include "GameFramework/Plugin/Editor/CharacterEditor/Model/PairedAnimationPreviewDriver.h"

namespace sw::editor
{
    /**
     * @class PairedAnimationPanel
     * @brief 페어드 애니메이션 편집 창입니다. 파일 머리말 참고.
     */
    class PairedAnimationPanel final : public EditorPreviewPanel
    {
    public:
        /** @brief 패널 id 입니다. */
        static constexpr const utf8* kPanelID = "charactereditor.pairedanimation";

        PairedAnimationPanel();

        const utf8*        getPanelTitle() const override { return "Paired Animation"; }
        void               drawDocumentContent() override;
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;
        bool               canSaveDocument() const override { return isDocumentLoadFailed() == false && _model.isUnsaved(); }

        const PairedAnimationEditModel& getModel() const { return _model; }

    private:
        /** @brief 모델이 끄는 구간을 쥘지 읽는 함수입니다(생성자로 넘긴다). ImGui 활성 항목과 오프셋 기즈모 끌기를 함께 본다. */
        EditInteraction     readEditInteraction() const;
        bool                canAcceptDocumentPath( string_view assetPath ) const override;
        ToolAssetLoadResult loadDocument( string_view path ) override;
        /**
         * @brief 파일의 저장 지점(편집 단계 번호)이 정본이다. 파일이 깨끗하면 스택 저장 지점을 지금 판으로 따라 찍는다.
         * @details 창 스택에는 저장이 쓰지 않는 미리보기 씬 편집도 오른다 — 스택 판 번호로 보면 저장할 것이 없는데 미저장으로 남는다(`canSaveDocument` 는 파일을 본다).
         */
        void syncDocumentDirty() override;
        void populatePreviewScene( Scene& scene ) override;
        /** @brief 맞춤(F)과 창을 처음 열 때의 카메라가 담을 구입니다. */
        bool findPreviewFrameSphere( float3& outCenter, float32& outRadius ) const override;
        /** @brief 문지르기 막대의 시각 · 길이 — 짝 애니메이션의 공유 시간축입니다. */
        bool readPreviewTimeline( float32& outTime, float32& outDuration ) const override;
        /** @brief 공유 시간축을 그 시각으로 옮깁니다(모든 역할이 따른다). */
        void seekPreviewTimeline( float32 seconds ) override;

        /** @brief 길이 칸과 역할 트랙(역할 구간 · 그 역할의 알림 키)을 그립니다. 키를 끌면 알림 시각이 옮겨 간다. */
        void drawTimeline();
        void drawRoleRows();
        void drawNotifyRows();
        void drawHistoryRow();
        /** @brief 모델 편집 결과를 상태 줄과 dirty 표시에 반영합니다. */
        void reportEdit( const expected<void>& result );

    private:
        struct RoleTracks;

        PairedAnimationEditModel               _model;
        EditorPreviewGizmo                     _gizmo;
        PairedAnimationPreviewDriver           _previewDriver;   ///< 역할마다 미리보기 오브젝트(씬 동기화는 Model/ 이 한다)
        vector<uint32>                         _listFiredNotify; ///< 지난 스크럽이 앞으로 지나며 울린 알림(표시용)
        string                                 _status;
        string                                 _editError;
        fixed_string<constant::buffer::kMax64> _newNotifyName;
        float32                                _previousScrubTime;
        EditorTimelineState                    _timelineState;  ///< 역할 트랙(`EditorTimeline`)의 키 끌기 · 입력 칸 상태
        int32                                  _selectedNotify; ///< 트랙에서 고른 알림(`_listNotify` 번호, 없으면 -1)
    };
} // namespace sw::editor
