/**
 * @file MarkComponent.h
 * @brief 조작 캐릭터의 표식(핑)입니다. 규칙은 `MarkBoard`, 보이기는 화면 마커(`ObjectiveMarkerComponent`)와 미니맵 경유지(`MinimapMarkerComponent`), 고르기는 핑 휠(`RadialMenuScreen`)입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Mark/MarkBoard.h"
#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class MarkComponent
     * @brief 표식을 세우고 만료시키며, 표식마다 가장자리에 붙는 미니맵 점 오브젝트를 둡니다.
     */
    REFLECT( Category = "UI", DisplayName = "Mark", Tooltip = "Places ping markers for the character on this object" )
    class SW_GAME_API MarkComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( MarkComponent );

        explicit MarkComponent( GameObject& owner );
        ~MarkComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 조준 자리(카메라 광선, 없으면 캐릭터 앞 `MarkRules::_reach`)에 @p kindName(`MarkKind` 이름) 표식을 세웁니다. 도배 제한 · 모르는 이름이면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Mark", Exec ) bool markAhead( const string& kindName );
        /** @brief 월드 자리에 표식을 세웁니다(같은 자리면 거둔다). @p target 이 있으면 그 대상을 따라갑니다. */
        [[nodiscard]] bool markAt( MarkKind kind, const float3& position, const GameObjectHandle& target = GameObjectHandle{} );
        /** @brief @p target 을 따라가는 표식(협동 클라이언트는 서버에 청해 둔 것)이 있으면 true 입니다(같은 대상을 다시 세우면 거두므로 먼저 묻는다). */
        bool hasTargetMark( const GameObjectHandle& target ) const;
        /** @brief 핑 휠을 엽니다. */
        [[nodiscard]] FUNCTION( Category = "Mark", Exec ) bool openMarkWheel();
        /** @brief 핑 휠의 칸 번호(`MarkKind` 차례)를 고릅니다. */
        void selectKind( int32 index );

        FUNCTION( Watch = "Mark.Spotting", Tooltip = "1 while the spot button is held (binoculars up)" )
        bool isSpotting() const { return _bSpotting == SW_TRUE; }
        FUNCTION( Watch = "Mark.Count", Tooltip = "Number of marks placed by the target" )
        int32 countMarks() const { return static_cast<int32>( _board.getMarks().size() ); }
        FUNCTION( Watch = "Mark.Kinds", Tooltip = "Kinds of the marks of the target, oldest first" )
        string describeKinds() const;
        FUNCTION( Watch = "Mark.NewestX", Tooltip = "World X of the newest mark of the target (0 when none)" )
        float32 getNewestPositionX() const { return _board.getMarks().empty() ? 0.0f : _board.getMarks().back()._position._x; }
        FUNCTION( Watch = "Mark.Team", Tooltip = "Team marks of the co-op group drawn by the target" )
        int32 countTeamMarks() const { return static_cast<int32>( _listTeamMark.size() ); }
        FUNCTION( Watch = "Mark.Outlined", Tooltip = "Tagged targets outlined through walls by the target" )
        int32 countOutlined() const { return static_cast<int32>( _listOutlined.size() ); }

    private:
        /** @brief 이번 틱의 버튼 입력을 적용합니다(틱 뒤). */
        void               applyInput();
        [[nodiscard]] bool placeAhead( MarkKind kind );
        /** @brief 핑 단추: 조준한 것이 아군(`CoopGroupComponent::isAlly`)이 아닌 전투원이면 적 지목, 아니면 이동 표식입니다. */
        [[nodiscard]] bool pingAhead();
        /** @brief 쌍안경을 들었거나 내렸을 때 화각을 맞추고, 든 동안 시선에 든 전투원에 적 표식을 답니다(틱 뒤). */
        void applySpot();
        /** @brief 폰이 있고 쌍안경 버튼을 누르고 있는지입니다. */
        [[nodiscard]] bool isSpotHeld() const;
        /** @brief 조준 자리입니다. 광선이 전투원(능력 컴포넌트 · 맞을 수 있는 것)에 닿았으면 @p outTarget 에 적습니다. */
        [[nodiscard]] optional<float3> findAimPoint( GameObjectHandle& outTarget ) const;
        /** @brief 대상을 따라가는 표식의 자리를 맞춥니다(틱 뒤). */
        void followTargets( GameObjectManager& manager );
        /** @brief 표식 목록에 맞춰 표시 오브젝트를 다시 둡니다(틱 뒤에). */
        void syncMarkers();
        void rebuildMarkers( GameObjectManager& manager );
        void destroyMarkers( GameObjectManager& manager );
        /** @brief 표식에 대상 @p target 이 있으면 그 메시에 가려진 부분의 윤곽(`OccludedOutline`)을 겁니다. */
        void outlineTarget( GameObjectManager& manager, MarkKind kind, const GameObjectHandle& target );
        void createMarker( GameObjectManager& manager, MarkKind kind, const float3& position );
        /** @brief 협동 파티의 보이는 표식이 바뀌었으면 표시를 다시 둡니다(틱 뒤). */
        void refreshTeamMarks( GameObjectManager& manager );
        /** @brief 폰이 있으면 그 버튼, 없으면 입력 맵의 같은 이름 액션이 이번 틱에 눌렸는지입니다. */
        [[nodiscard]] bool wasPressed( optional<int32> button, const hashed_string& action ) const;

    private:
        PROPERTY( Category = "Mark", DisplayName = "Rules" )
        MarkRules _rules{};
        PROPERTY( Category = "UI", DisplayName = "Wheel Document" )
        AssetRef<UIDocumentAsset> _wheelDocument{};
        PROPERTY( Category = "Input", DisplayName = "Wheel Button", Tooltip = "Pawn button that opens the ping wheel (empty: none)" )
        hashed_string _wheelButton{};
        PROPERTY( Category = "Input", DisplayName = "Ping Button", Tooltip = "Pawn button that pings ahead: an enemy mark on the fighter in sight, else a move mark (empty: none)" )
        hashed_string _pingButton{};
        PROPERTY( Category = "Input", DisplayName = "Spot Button", Tooltip = "Pawn button held to look through binoculars and tag enemies in sight (empty: none)" )
        hashed_string _spotButton{};
        PROPERTY( Category = "Mark", DisplayName = "Spot Magnification", Min = 1.0, Tooltip = "Magnification of the first-person view while the spot button is held" )
        float32 _spotMagnification{ 4.0f };
        PROPERTY( Transient )
        UIOwnedScreen _screen;
        PROPERTY( Transient )
        optional<int32> _spotIndex;
        PROPERTY( Transient )
        optional<int32> _wheelIndex;
        PROPERTY( Transient )
        optional<int32> _pingIndex;
        PROPERTY( Transient )
        MarkBoard _board;
        PROPERTY( Transient )
        MarkBoard _sentBoard; ///< 협동 클라이언트가 서버에 청한 표식. 그리지 않는다 — 서버 보드를 같은 규칙으로 미리 돌려 다시 청해 거두지 않는다
        PROPERTY( Transient )
        vector<GameObjectHandle> _listMarker;
        PROPERTY( Transient )
        vector<GameObjectHandle> _listOutlined;
        PROPERTY( Transient )
        vector<CoopMark> _listTeamMark; ///< 지금 그린 팀 표식
        PROPERTY( RuntimeState )
        uint8                  _bSpotting : 1; ///< 지난번에 쌍안경을 들었다 — 내릴 때 화각을 되돌린다
        [[maybe_unused]] uint8 _reserved  : 7;
    };
} // namespace sw
