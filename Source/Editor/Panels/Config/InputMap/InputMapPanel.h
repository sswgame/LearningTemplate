/**
 * @file InputMapPanel.h
 * @brief InputMap XML 을 시각적으로 편집하는 ImGui 패널입니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/String/fixed_string.h"

#include "Editor/Panels/Config/InputMap/Model/InputMapViewModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorDocumentPanel.h"
#include "Editor/Shell/Widget/Model/EditorTextFieldDraft.h"
#include "Editor/Shell/Widget/Model/EditorTimelineState.h"

namespace sw::editor
{
    /**
     * @class InputMapPanel
     * @brief 액션, 레이어, 바인딩, 트리거, 모디파이어를 시각적으로 편집하고, 입력 장치 상태를 실시간으로 보여 주는 에디터 패널입니다.
     * @details 상태와 명령은 `InputMapViewModel`(Model/, ImGui 없음)가 들고, 이 패널은 그리기 · 입력칸 · 문서 dirty 만 든다.
     *          여는 길은 문서 기반(`EditorDocumentPanel`, Data 종류 가운데 입력 맵 · 입력 맵 묶음)이다 — 경로 칸 · 콘텐츠 브라우저 · `asset.openScratch` 가 모두 워크스페이스 포커스로 연다.
     *          예전에는 경로 칸만 여는 자체 길이라 시나리오가 사본(`scratch/…`)을 가리킬 수 없었다. 포커스가 없으면 처음 문서는 데이터의 디버그 키 맵이다.
     */
    class InputMapPanel : public EditorDocumentPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelCollectionSubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "input_map";

        InputMapPanel();
        ~InputMapPanel() override = default;

        const utf8* getPanelTitle() const override { return "Input Map Editor"; }

        EditorDockSlot getDefaultDockSlot() const override { return EditorDockSlot::Floating; } // 도구 창 — 문서 기반의 기본(가운데 탭)이 아니라 옮기기 전처럼 떠 있는 창

        /** @brief 감시 값용입니다. 선택한 액션의 바인딩 수를 반환합니다. 선택한 액션이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetSelectedBindingCount( uint32& outCount ) const { return _document.tryGetSelectedBindingCount( outCount ); }
        /** @brief 감시 값용입니다. 선택한 액션의 0번 바인딩의 발화 규칙(`ActionTrigger` 번호)을 반환합니다. 선택한 액션이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetSelectedTrigger( uint32& outTrigger ) const { return _document.tryGetSelectedTrigger( outTrigger ); }
        /** @brief 감시 값용입니다. 지난 프레임에 찾은 바인딩 충돌 수를 반환합니다. */
        uint32 getConflictCount() const { return static_cast<uint32>( _document.getConflicts().size() ); }

        /** @brief 패널이 내려갈 때 재생 중인 리플레이를 입력에서 뗍니다(`InputMapViewModel::releaseInput`). */
        void shutdown() override { _document.releaseInput(); }

    protected:
        /** @brief 입력 맵 파일(`*.input.xml`)과 입력 맵 묶음(게임 설정 파일)만 받습니다(`InputMapViewModel::isDocumentPath`). */
        bool canAcceptDocumentPath( string_view assetPath ) const override;
        /** @brief 탭이 가려져도 녹화 · 재생은 이어진다 — 게임 뷰를 앞에 두고 녹화한다. 그래서 문서는 가려진 프레임에도 돈다. */
        void onPanelCollapsed() override;
        /** @brief 닫으면 녹화를 끝내고 재생 중인 리플레이를 뗍니다. 닫힌 패널은 `update` 이 돌지 않아 끝난 재생을 뗄 사람이 없다. */
        void onPanelClosed() override { _document.releaseInput(); }
        void drawDocumentContent() override;

        /**
         * @brief InputMap XML 을 씁니다.
         * @details dirty 비트는 기반 클래스가 보관한다. 그래서 Ctrl+S(`saveFocusedOrScene`)와 종료 확인이 이 패널의 편집을 본다.
         */
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;

        /** @brief 편집하는 맵의 저장 글입니다(문서 되돌리기 — 감사 E-13). 묶음이면 파일마다 몫을 잇는다(`InputMapViewModel::captureText`). */
        string captureDocumentText() const override;

        /** @brief 되돌리기가 준 글로 맵을 다시 읽습니다. */
        [[nodiscard]] bool applyDocumentText( string_view text ) override;

    private:
        /** @brief Mappings 탭을 그립니다. 왼쪽은 레이어와 액션 목록이고 오른쪽은 선택한 액션의 바인딩, 발화 규칙, 충돌, 글리프입니다. 언리얼 Enhanced Input 의 한 화면에 해당합니다. */
        void drawMappingsTab();
        /** @brief 액션 목록을 그립니다. 선택, 충돌 표시, 상태를 보여 줍니다. */
        void drawActionList();
        /** @brief 경로가 게임의 입력 맵 묶음이면 읽은 파일을 차례대로 보입니다. */
        void drawSourceFiles();
        /** @brief 선택한 액션의 바인딩, 발화 규칙, 충돌, 플랫폼 글리프를 그립니다. */
        void drawActionDetails();
        /** @brief 바인딩 한 줄(키 글리프 · 레이어 · 트리거 콤보 · 다시 잡기 · 지우기 · 시간 · 횟수 · Negate · 이름)을 그립니다. 지우기를 눌렀으면 true 입니다(부르는 쪽이 줄을 다 그린 뒤 지운다). */
        [[nodiscard]] bool drawBindingRow( const hashed_string& action, uint32 bindIndex, const ActionBinding& binding );
        /** @brief 레이어 콤보입니다. 새로 고른 레이어(@p current 와 다른 것)를 돌려주고, 고르지 않았으면 비어 있습니다. */
        optional<hashed_string> drawLayerCombo( const utf8* pID, const hashed_string& current );
        /** @brief 바인딩의 발화 규칙(트리거) 콤보입니다. */
        void drawTriggerCombo( const hashed_string& action, uint32 bindIndex );
        /** @brief 트리거 콤보 뒤의 발화 시간 · 누름 횟수 · Negate 필드입니다. 오른쪽 끝 @p rightEdgeX 에 안 들어가면 다음 줄로 내립니다. */
        void drawTriggerParams( const hashed_string& action, uint32 bindIndex, const ActionBinding& binding, float32 rightEdgeX );
        /** @brief 바인딩 이름 칸입니다. 칸을 떠날 때 모델에 넘깁니다. */
        void drawBindingName( const hashed_string& action, uint32 bindIndex, const ActionBinding& binding );
        /** @brief 선택한 액션이 낀 키 충돌 목록과 다시 잡기 · 비우기 버튼입니다. */
        void drawActionConflicts( const hashed_string& action );
        /** @brief 플랫폼별 버튼 글리프 목록입니다. */
        void drawPromptGlyphs( const hashed_string& action );
        /** @brief Debug 탭을 그립니다. 장치 상태, 그래프, 뷰포트 HUD, 명령 패턴 테스트를 접을 수 있는 섹션으로 둡니다. */
        void drawDebugTab();
        /** @brief 명령 패턴(숫자 패드 표기) 테스트 섹션을 그립니다. */
        void drawCommandPatternTester();
        void drawDeviceMonitorTab();

        /** @brief 키보드 실시간 상태를 그립니다(모델이 모은 장치 값). */
        void drawKeyboardMonitor( const InputMapDeviceState& state );
        /** @brief 마우스 실시간 상태를 그립니다(모델이 모은 장치 값). */
        void drawMouseMonitor( const InputMapDeviceState& state );
        /** @brief 게임패드 실시간 상태와 진동 시험 단추를 그립니다(모델이 모은 장치 값 · 진동은 모델 명령). */
        void drawGamepadMonitor( const InputMapDeviceState& state );
        void drawInputGraphTab();
        void drawInputSimulatorTab();
        void drawInputReplayTab();
        /** @brief 입력 녹화 시작 · 중지 줄입니다. */
        void drawRecordControls( const InputMapViewModel::ReplayView& replay, bool bPlaying );
        /** @brief 녹화한 입력의 재생 · 일시정지 · 한 프레임 이동 · 타임라인 슬라이더입니다. */
        void drawPlaybackControls( const InputMapViewModel::ReplayView& replay, bool bPlaying, uint32 currentFrame );
        void drawViewportOverlayTab();

        void drawLayerList();
        void drawAddActionSection();
        void drawCaptureModal();
        void drawGamepadStickVisualizer( const utf8* pLabel, float32 stickX, float32 stickY, float32 deadzone );

    private:
        /** @brief 기반이 고른 경로 @p path 의 맵을 읽습니다. 읽지 못하면 `Invalid` 라 저장이 막히고 편집 중인 바인딩은 그대로다. */
        ReadResult loadDocument( string_view path ) override;

    private:
        /** @brief 처음 여는 맵입니다(`InputMapViewModel::getDefaultDocument`). */
        string getDefaultDocumentPath() const override;

    private:
        InputMapViewModel                      _document;    ///< 편집하는 InputMap · 리플레이와 명령
        InputMapDeviceState                    _deviceState; ///< 장치 모니터가 그리는 값(프레임마다 모델이 다시 채우는 재사용 버퍼)
        string                                 _newActionName;
        string                                 _newLayerName;
        EditorTextFieldDraft                   _bindingNameDraft;       ///< 바인딩 이름 칸 초안(`EditorWidgets::drawCommittedText`)
        vector<hashed_string>                  _listVisibleAction;      ///< 필터를 지난 액션. 프레임마다 다시 채우는 재사용 버퍼
        vector<InputMapConflictView>           _listActionConflictView; ///< 고른 액션의 충돌 줄. 프레임마다 다시 채우는 재사용 버퍼
        EditorTimelineState                    _replayTimeline;         ///< 리플레이 프레임 막대(`EditorTimeline` 눈금자)의 입력 칸 상태
        string                                 _testComboPattern;
        float32                                _testVibrationLeft;
        float32                                _testVibrationRight;
        float2                                 _virtualStick;
        fixed_string<constant::buffer::kMax64> _actionFilter; ///< 액션 목록의 검색어
        InputActionValueType                   _newActionValueType;
        int32                                  _newLayerPriority;
        int32                                  _keyToInject;
        uint8                                  _bSelectFirstTab : 1; ///< 새 인스턴스의 첫 그리기 — ImGui 가 탭 막대 id 로 기억한 앞 인스턴스의 탭이 아니라 Mappings 로 연다
        [[maybe_unused]] uint8                 _reserved        : 7;
    };
} // namespace sw::editor
