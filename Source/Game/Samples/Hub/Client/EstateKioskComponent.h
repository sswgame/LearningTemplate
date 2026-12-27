/**
 * @file EstateKioskComponent.h
 * @brief 거점 경영 화면입니다. 농부 폰에 붙고, 누른 줄을 거점 디렉터(`EstateGameModeComponent`)의 명령으로 넘깁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class EstateGameModeComponent;

    /**
     * @class EstateKioskComponent
     * @brief 거점 · 일꾼 · 창고 · 작업 · 대화를 줄 목록으로 보이고 고르게 합니다.
     */
    REFLECT( Category = "UI", DisplayName = "Estate Counter", Tooltip = "Opens the estate management screen of the farm" )
    class EstateKioskComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit EstateKioskComponent( GameObject& owner );
        ~EstateKioskComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 거점 화면을 엽니다. 이미 열렸거나 거점 디렉터가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "UI", Exec ) bool openEstate();
        /** @brief 화면의 줄 @p row 를 누릅니다(개발 명령 · 시나리오도 이 길로 고른다). */
        [[nodiscard]] FUNCTION( Category = "UI", Exec ) bool pickEstateRow( int32 row );
        /** @brief 지금 줄 목록을 만듭니다. */
        void populateRows( vector<PanelRow>& outListRow );

        FUNCTION( Watch = "EstateScreen.Open", Tooltip = "Whether the estate screen of the target is open" )
        bool isScreenOpen() const { return _screen.find() != nullptr; }

        // 줄 명령이다. 줄(`PanelRow::_command`)이 함수 이름으로 부른다(`RowPanelScreen::runCommand`) — 명령을 더하면 여기 함수 하나를 더하고 줄이 그 이름을 싣는다.
        // @p id 는 거점 · 일꾼 · 물건 · 작업 · 사람 · 화제 id, @p argument 는 거점 · 고용 번호다. 규칙이 거절하면 false 다.
        FUNCTION( Category = "Estate Row", Tooltip = "Connect the node id" )
        bool connectNode( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Disconnect the node id" )
        bool disconnectNode( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Hire the worker id at the node of index argument" )
        bool hireWorker( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Feed the food id to the hired worker of index argument" )
        bool feedWorker( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Dismiss the worker id" )
        bool dismissWorker( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Sell one of the item id from the town of index argument" )
        bool sellGoods( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Take all of the item id from the town of index argument" )
        bool withdrawGoods( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Ship all of the item id between two towns (argument: from * 1000 + to)" )
        bool shipGoods( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Store the carried item id in the town of index argument" )
        bool depositGoods( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Run the job id" )
        bool runJob( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Start talking to the person id" )
        bool startTalk( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Pick the topic id in the talk" )
        bool pickTopic( const hashed_string& id, int32 argument );

    private:
        EstateGameModeComponent* findDirector() const;
        void                     handleRow( int32 row );

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( Category = "Input", DisplayName = "Open Button", Tooltip = "Pawn button that opens the screen (empty: none)" )
        hashed_string _openButton{};
        PROPERTY( Category = "Scene", DisplayName = "Game Mode", Tooltip = "Object with the EstateGameModeComponent" )
        GameObjectHandle _gameMode{};
        PROPERTY( Transient )
        UIOwnedScreen _screen;
        PROPERTY( Transient )
        optional<int32> _openIndex;
    };
} // namespace sw
