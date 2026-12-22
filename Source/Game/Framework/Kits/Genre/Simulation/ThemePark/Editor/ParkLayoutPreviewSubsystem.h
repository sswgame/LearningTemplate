/**
 * @file ParkLayoutPreviewSubsystem.h
 * @brief ThemePark 배치 파일을 찾아 읽어 모델(`ParkLayoutViewModel`)에 넘기는 서브시스템입니다(ImGui 에 의존하지 않습니다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"

#include "Editor/Common/EditorSubsystem.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Editor/Model/ParkLayoutViewModel.h"

namespace sw::editor
{
    /**
     * @class ParkLayoutPreviewSubsystem
     * @brief 활성 게임 팩의 공원 배치 · 코스터 파일을 읽어 모델에 넘깁니다. 폴더 감시가 바뀌었다고 알리면 다시 읽습니다.
     * @details 이 확장이 기여하는 에디터 서브시스템이다(`SW_EDITOR_SUBSYSTEM`) — 패널과 시각화가 `find()` 로 같이 본다.
     *          프레임워크는 게임 이름을 모른다. 배치 · 코스터 파일은 활성 팩 루트(`GameConfig`)와 데이터 종류(`ParkLayout::kDataKind` ·
     *          `CoasterLayoutCatalog::kDataKind`)로 찾는다(`GamePackDataUtil`). 팩에 배치 파일이 없으면 `isMissing()` 이고 다른 게임의 파일로 대체하지 않는다.
     *          프레임마다 파일을 읽지 않는다 — 언리얼 · 유니티처럼 폴더 감시(`IContentFolderWatch`)의 알림을 기다린다. 이 플랫폼에 감시자가 없으면 그때만 내용을 매번 비교한다.
     */
    class ParkLayoutPreviewSubsystem final : public EditorSubsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "ParkLayoutPreviewSubsystem" );
        void resetToFreshEditor() override
        {
            _model   = ParkLayoutViewModel{}; // 다음 `refresh` 가 다시 읽는다
            _bWarned = SW_FALSE;
        }

        ParkLayoutPreviewSubsystem();

        /** @brief 에디터 범위에 걸린 이 서브시스템입니다. 프레임 앞 sync 전이면 nullptr 입니다. 패널 View 가 작업 공간 헤더(`EditorSubsystems.h`) 없이 찾는 창구다(`docs/agents/EditorUI.md` MVVM). */
        [[nodiscard]] static ParkLayoutPreviewSubsystem* find();

        /**
         * @brief 처음이거나 파일이 바뀌었으면 다시 읽습니다. 다시 읽었으면(처음, 바뀜, @p bForce) true 를 반환합니다. 읽기에 실패해도 true 이고 결과는 `isLoaded` 입니다.
         * @details 팩에 배치 파일이 없으면 미리보기를 비우고 `isMissing()` 이 된다. 파일이 틀리면 미리보기를 비우고 내용이 바뀔 때마다 한 번 경고한다.
         */
        bool refresh( bool bForce = false );
        /** @brief 모델의 선분을 테마 색으로 @p outListLine 뒤에 붙입니다. */
        void appendSegments( vector<EditorVisualizerLine>& outListLine ) const;

        const ParkLayoutViewModel&     getModel() const { return _model; }
        ParkLayoutViewModel&           editModel() { return _model; }
        const vector<ParkRidePreview>& getRides() const { return _model.getRides(); }
        bool                           isLoaded() const { return _model.getState() == ParkLayoutState::Loaded; }
        /** @brief 활성 게임 팩에 공원 배치 파일이 없습니다(이 게임은 공원 배치 데이터가 없다). */
        bool isMissing() const { return _model.getState() == ParkLayoutState::Missing; }
        /** @brief 마지막으로 찾은 배치 파일 경로입니다. 경로를 만들 수 없었으면 그 이유입니다. */
        const string& getLayoutPath() const { return _layoutPath; }

    private:
        /** @brief 배치 · 코스터 파일이 있는 폴더를 감시합니다. 경로가 그대로면 아무것도 하지 않습니다. */
        void syncWatch( const string& coasterPath );
        void onDataFolderChanged() { _bFolderChanged = SW_TRUE; }
        /**
         * @brief 열린 씬을 맵으로 적은 미니게임 이름입니다. 미니게임 정의를 모두 읽는 일이라 팩 · 씬이 그대로이고 폴더 감시가 바뀌었다고 알리지 않았으면 지난 결과를 씁니다(명령 사용 가능 판정이 프레임마다 부른다).
         * @details 다른 폴더의 미니게임 정의가 맵을 바꾼 것은 감시하지 않는다 — 씬을 바꾸거나 강제로 다시 읽을 때 반영된다.
         */
        const string& refreshOwnerOfActiveScene( const string& packRoot, string_view sceneID, bool bForce );

    private:
        /** @brief `refreshOwnerOfActiveScene` 의 지난 결과와 그 열쇠입니다. */
        struct OwnerCache
        {
            string _packRoot;
            string _sceneID;
            string _owner;
            uint8  _bValid : 1;
        };

        ParkLayoutViewModel _model;
        OwnerCache          _ownerCache{};
        Subscription        _layoutWatch;  ///< 배치 파일 폴더 감시
        Subscription        _coasterWatch; ///< 코스터 파일 폴더 감시(배치와 같은 폴더면 비어 있다)
        string              _layoutPath;   ///< 활성 팩의 배치 파일(`ParkLayout::kDataKind`)
        string              _watchedLayoutPath;
        string              _watchedCoasterPath;
        uint8               _bFolderChanged : 1; ///< 폴더 감시가 알린 뒤 아직 다시 읽지 않았다
        uint8               _bWarned        : 1; ///< 경로 · 읽기 실패를 알렸다(읽히면 다시 알린다)
        uint8               _bPathsFresh    : 1; ///< 지금 소유자로 배치 · 코스터 경로를 만들고 파일이 있음을 봤다(소유자 열쇠가 바뀌면 꺼진다 — 프레임마다 경로 · 파일 확인을 하지 않게 한다)
    };
} // namespace sw::editor
