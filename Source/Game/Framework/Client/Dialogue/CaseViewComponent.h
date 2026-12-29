/**
 * @file CaseViewComponent.h
 * @brief 추리 어드벤처의 화면입니다: 대화 HUD(화자 · 타자 글 · 신뢰 · 자물쇠 · 외침), 집중선 · 확대 연출, 할 일 메뉴 · 법정 기록(3D 살피기) · 지난 대화.
 * @details 규칙은 `DialogueRunnerComponent` · `InvestigationComponent` · `ForensicComponent` 가 갖고 여기는 읽어 보이고 명령만 부른다.
 *          같은 오브젝트의 `HUDControllerComponent` 문서에 글자 위젯 `Speaker` · `Line` · `Trust` · `Locks` · `Shout` 가 있어야 한다.
 *          메뉴 · 기록 · 지난 대화는 `RowPanelScreen` 한 화면의 쪽(page)이다(역전재판의 법정 기록 · 대화 이력).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"
#include "Game/Framework/Runtime/Character/Control/ICommandable.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class BitReader;
    class DialogueRunnerComponent;
    class GameObjectManager;

    /** @brief 메뉴 화면이 보이는 쪽입니다. */
    ENUM()
    enum class CaseViewPage : uint8
    {
        Actions = 0, ///< 지금 할 수 있는 일
        Record,      ///< 법정 기록(증거 · 3D 살피기)
        Log,         ///< 지난 대화
    };

    /** @brief 법정 기록의 증거를 3D 로 살필 때 켜는 씬 오브젝트입니다. */
    REFLECT()
    struct SW_GAME_API CaseInspectModel
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Evidence id of the dialogue graph" )
        hashed_string _evidence{};
        PROPERTY( Required, Tooltip = "Scene object with the model, inactive until examined" )
        GameObjectHandle _object{};
    };

    /** @brief 추리 어드벤처의 HUD 와 메뉴를 갖는 컴포넌트입니다. */
    REFLECT( Category = "UI", DisplayName = "Case View", Tooltip = "Court and investigation presentation: dialogue HUD, record, log, interjection" )
    class SW_GAME_API CaseViewComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( CaseViewComponent );

        PROPERTY( Category = "Case View", DisplayName = "Menu Document", Tooltip = "Row list document of the action menu" )
        AssetRef<UIDocumentAsset> _menuDocument;
        PROPERTY( Category = "Case View", DisplayName = "Speed Lines", Tooltip = "Scene object shown while an interjection is on screen" )
        GameObjectHandle _speedLines{};
        PROPERTY( Category = "Case View", DisplayName = "Camera", Tooltip = "Camera that zooms in while watching for a tic" )
        GameObjectHandle _camera{};
        PROPERTY( Category = "Case View", DisplayName = "Witness", Tooltip = "Scene object that twitches while the tic is on screen" )
        GameObjectHandle _witness{};
        PROPERTY( Category = "Case View", DisplayName = "Zoom", Tooltip = "Orthographic height factor while watching for a tic", Min = 0.1, Max = 1 )
        float32 _perceiveZoom{ 0.5f };
        PROPERTY( Category = "Case View", DisplayName = "Models", Tooltip = "3D model of each examinable evidence" )
        vector<CaseInspectModel> _listModel{};

        explicit CaseViewComponent( GameObject& owner );
        ~CaseViewComponent() override = default;

        void onTick( TickContext& context ) override;
        void onEndPlay() override;

        /** @brief 메뉴의 쪽을 `Actions` · `Record` · `Log` 이름으로 바꿉니다. 모르는 이름은 false 입니다. */
        FUNCTION( DevCommand = "case.page", Tooltip = "Show a page of the case menu" )
        bool showPage( string_view pageName );
        /** @brief 지금 쪽의 @p row 번째 줄을 누릅니다. 누를 수 없는 줄은 false 입니다. */
        FUNCTION( DevCommand = "case.pick", Tooltip = "Press a row of the case menu" )
        bool pickRow( int32 row );
        /** @brief `ICommandable` 포트의 몸통입니다 — 재생이 기록된 메뉴 명령을 다시 냅니다. 메뉴 화면 없이도 돈다. */
        void receiveCommand( BitReader& reader, const AcceptedGameCommand& accepted );

        // 줄 명령이다. 메뉴 줄(`PanelRow::_command`)과 리플레이가 함수 이름으로 부른다(`GameCommandCall`) — 명령을 더하면 여기 `FUNCTION( Command )` 함수 하나를 더하고 줄이 그 이름을 싣는다.
        // 인자의 뜻은 명령마다 다르다(@p id 는 쪽 · 증거 · 장소 · 감식 id, @p argument 는 선택지 · 증거 · 칸 번호). 규칙이 거절하면 false 다.
        FUNCTION( Command, Category = "Case Menu", Tooltip = "Show the page named by id (Actions, Record, Log)" )
        bool openPage( const hashed_string& id, int32 argument );
        FUNCTION( Command, Category = "Case Menu", Tooltip = "Advance the dialogue" )
        bool confirm( const hashed_string& id, int32 argument );
        FUNCTION( Command, Category = "Case Menu", Tooltip = "Pick the choice of index argument" )
        bool choose( const hashed_string& id, int32 argument );
        FUNCTION( Command, Category = "Case Menu", Tooltip = "Set the playback mode named by id" )
        bool setMode( const hashed_string& id, int32 argument );
        FUNCTION( Command, Category = "Case Menu", Tooltip = "Press the current statement" )
        bool press( const hashed_string& id, int32 argument );
        FUNCTION( Command, Category = "Case Menu", Tooltip = "Present the evidence id against the current statement" )
        bool present( const hashed_string& id, int32 argument );
        FUNCTION( Command, Category = "Case Menu", Tooltip = "Go back to the previous statement" )
        bool rewind( const hashed_string& id, int32 argument );
        FUNCTION( Command, Category = "Case Menu", Tooltip = "Hold the current statement for comparison" )
        bool mark( const hashed_string& id, int32 argument );
        FUNCTION( Command, Category = "Case Menu", Tooltip = "Compare the held statement with the current one" )
        bool contrast( const hashed_string& id, int32 argument );
        FUNCTION( Command, Category = "Case Menu", Tooltip = "Start watching the witness for a tic" )
        bool perceive( const hashed_string& id, int32 argument );
        FUNCTION( Command, Category = "Case Menu", Tooltip = "Call out the tic" )
        bool catchTic( const hashed_string& id, int32 argument );
        FUNCTION( Command, Category = "Case Menu", Tooltip = "Examine the evidence id in 3D" )
        bool inspect( const hashed_string& id, int32 argument );
        FUNCTION( Command, Category = "Case Menu", Tooltip = "Turn the examined evidence (argument 0: sideways, 1: tilt)" )
        bool rotate( const hashed_string& id, int32 argument );
        FUNCTION( Command, Category = "Case Menu", Tooltip = "Look closer at the examined evidence" )
        bool look( const hashed_string& id, int32 argument );
        FUNCTION( Command, Category = "Case Menu", Tooltip = "Move to the location id" )
        bool move( const hashed_string& id, int32 argument );
        FUNCTION( Command, Category = "Case Menu", Tooltip = "Examine the spot id" )
        bool examine( const hashed_string& id, int32 argument );
        FUNCTION( Command, Category = "Case Menu", Tooltip = "Show the evidence of index argument to the person at spot id" )
        bool showClue( const hashed_string& id, int32 argument );
        FUNCTION( Command, Category = "Case Menu", Tooltip = "Connect the evidence id with the evidence of index argument" )
        bool connectClue( const hashed_string& id, int32 argument );
        FUNCTION( Command, Category = "Case Menu", Tooltip = "Begin the forensic test id" )
        bool beginTest( const hashed_string& id, int32 argument );
        FUNCTION( Command, Category = "Case Menu", Tooltip = "Apply the active forensic test to the cell of index argument" )
        bool applyTest( const hashed_string& id, int32 argument );
        FUNCTION( Command, Category = "Case Menu", Tooltip = "Match the active forensic test with the candidate id" )
        bool matchTest( const hashed_string& id, int32 argument );

        FUNCTION( Watch = "Case.Page", Tooltip = "Page of the case menu" )
        CaseViewPage getPage() const { return _page; }
        FUNCTION( Watch = "Case.Rows", Tooltip = "Rows of the current page" )
        uint32 countRows() const;
        FUNCTION( Watch = "Case.Zoom", Tooltip = "1 while the camera is zoomed in" )
        bool isZoomed() const { return _baseOrthoHeight > 0.0f; }
        FUNCTION( Watch = "Case.Twitch", Tooltip = "1 while the witness is twitching" )
        bool isWitnessTwitching() const { return _bTwitching; }
        FUNCTION( Watch = "Case.SpeedLines", Tooltip = "1 while the speed lines are on" )
        bool areSpeedLinesOn() const { return isObjectOn( _speedLines ); }
        FUNCTION( Watch = "Case.Model", Tooltip = "1 while the 3D model of the examined entry is on" )
        bool isModelShown() const;

    private:
        /** @brief 틱 뒤에 HUD · 연출 · 메뉴를 러너 상태에 맞춥니다(게임 스레드). */
        void update( GameObjectManager& manager );
        void updateHUD( const DialogueRunnerComponent& runner ) const;
        void updateStage( GameObjectManager& manager, const DialogueRunnerComponent& runner );
        void openMenu();
        /** @brief 씬 오브젝트 @p handle 이 켜져 있는지입니다. */
        bool isObjectOn( GameObjectHandle handle ) const;

        /** @brief 줄 명령 하나(함수 이름 @p command · id · 인자)를 명령 입구로 내고 그 함수를 부릅니다(라이브 · 재생이 같은 함수를 부른다). 재생 중이거나 규칙이 거절하면 false 입니다. */
        [[nodiscard]] bool submit( const hashed_string& command, const hashed_string& id, int32 argument );
        /** @brief 적은 명령 바이트를 읽어 줄 명령 함수를 부릅니다(라이브 · 재생). 깨졌거나 `FUNCTION( Command )` 가 아닌 이름이면 부르지 않고 비어 있습니다. */
        [[nodiscard]] optional<bool> runRecordedCommand( BitReader& reader );

        void populateRows( vector<PanelRow>& outListRow );
        void populateActionRows( const DialogueRunnerComponent& runner, vector<PanelRow>& outListRow ) const;
        void populateRecordRows( const DialogueRunnerComponent& runner, vector<PanelRow>& outListRow ) const;
        void handleRow( int32 row );
        /** @brief 줄 목록이 달라졌는지 보는 수입니다. */
        uint64 pollRevision();

    private:
        PROPERTY( Transient )
        UIOwnedScreen _menu;
        PROPERTY( Transient )
        CaseViewPage _page{ CaseViewPage::Actions };
        PROPERTY( Transient )
        float32 _baseOrthoHeight{ 0.0f }; ///< 확대 전 카메라 높이(0: 확대 아님)
        PROPERTY( Transient )
        bool _bMenuFailed{ false }; // NOLINT(sw-bool-flag): 상태 칸이다. 메뉴 문서를 못 열었다
        PROPERTY( Transient )
        float3 _witnessBaseRotation{}; ///< 움찔거리기 전 증인의 회전
        PROPERTY( Transient )
        bool _bTwitching{ false }; // NOLINT(sw-bool-flag): 상태 칸이다. 증인이 지금 기울어 있다
        PROPERTY( Interface = ICommandable )
        GameCommandReceiverPort<CaseViewComponent> _commandReceiverPort{ *this };
    };
} // namespace sw
