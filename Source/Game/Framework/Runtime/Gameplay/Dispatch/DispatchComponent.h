/**
 * @file DispatchComponent.h
 * @brief 신고된 사건에 구급 · 경찰을 보냅니다. 수배 단계도 같은 길로 부르고, 심각하면 둘레의 차로를 막습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/BarkState.h"
#include "Game/Framework/Runtime/Gameplay/Dispatch/DispatchCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Dispatch/DispatchIncident.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    struct LawPursuitDef;

    /**
     * @class DispatchComponent
     * @brief 씬에 하나 두는 출동 관리자입니다. 접수(`report`) → 출발 → 도착 → 철수를 사건마다 돌리고, 순간마다 무전을 냅니다.
     * @details 사람은 가장 가까운 거점(`DispatchStationComponent`)에서 내비메시(`NavMeshAgentComponent`)로 걸어가고, 봉쇄 차는 통행 차(`TrafficVehicleComponent`)를 차로에 세워 뒤차를 막는다.
     *          서버(단독 실행 포함)만 돌린다. 세운 것은 파생 오브젝트라 세이브 · 상태 해시에 들지 않고 사건도 싣지 않는다 — 불러온 판의 수배는 다음 `updatePursuit` 이 다시 부른다.
     *          보낸 보안관이 플레이어를 보고 잡는 일은 프리팹의 `LawWitnessComponent` 와 게임의 법 규칙이 한다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Dispatch", Tooltip = "Sends medics, police and road blocks from the nearest station to reported incidents and wanted players" )
    class SW_GAME_API DispatchComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( DispatchComponent );

        explicit DispatchComponent( GameObject& owner );
        ~DispatchComponent() override = default;

        /** @brief 카탈로그를 받습니다. 읽지 못하면 오류를 남기고 신고를 받지 않습니다. */
        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        /** @brief 세운 것을 지웁니다. */
        void onEndPlay() override;

        /**
         * @brief 월드 자리 @p position 의 사건을 서비스 @p serviceID 에 알립니다(틱 밖).
         * @return 서버가 아니거나, 모르는 서비스이거나, 맡을 거점이 없으면 오류를 남기고 false 입니다(클라이언트는 오류 없이 false).
         */
        [[nodiscard]] bool report( const hashed_string& serviceID, const float3& position, int32 severity );
        /**
         * @brief 수배 추적 @p pPursuit 을 법 서비스(`lawService`)의 사건 하나로 잇습니다. 법을 도는 게임이 프레임마다 부릅니다(틱 밖). nullptr 이면 거둡니다.
         * @details 심각도는 추적의 단계(`_level`), 사람 수는 보안관 수(`_lawmen`)다. 자리는 법이 볼 때(@p bSeen)만 고친다 — 놓치면 마지막으로 본 자리로 간다.
         */
        void updatePursuit( const LawPursuitDef* pPursuit, const float3& targetPosition, bool bSeen );

        FUNCTION( Watch = "Dispatch.Active", Tooltip = "Incidents the Dispatch component on target is handling, including the ones returning" )
        int32 getActiveCount() const { return static_cast<int32>( _listIncident.size() ); }
        FUNCTION( Watch = "Dispatch.OnScene", Tooltip = "Responders of the Dispatch component on target standing at their incident" )
        int32 getOnSceneCount() const { return _onSceneCount; }
        FUNCTION( Watch = "Dispatch.Blocks", Tooltip = "Cars the Dispatch component on target holds across a road" )
        int32 countBlocks() const;
        FUNCTION( Watch = "Dispatch.Radio", Tooltip = "Line id the dispatch radio on target is speaking (empty when silent)" )
        string getRadioLine() const { return string( _radio.getSpeakingLineID().view() ); }

    private:
        /** @brief 서버이고 카탈로그가 있으면 true 입니다. */
        bool canDispatch( const GameObjectManager& manager ) const;
        /** @brief 접수합니다. 까닭 있는 거절은 오류를 남기고 nullptr 입니다. */
        DispatchIncident* addIncident( const GameObjectManager& manager, const hashed_string& serviceID, const float3& position, int32 severity );
        /** @brief 한 프레임의 일입니다(틱 뒤). */
        void update( GameObjectManager& manager, float32 deltaSeconds );
        /** @param bInterval 이번 프레임이 주기(`DispatchCatalogRootParams::_interval`)면 true 입니다. 봉쇄는 이때만 봅니다. */
        void updateIncident( GameObjectManager& manager, DispatchIncident& inoutIncident, float32 deltaSeconds, bool bInterval );
        /** @brief 돌아온 사람 · 돌아갈 길이 없는 사람을 떠난 것으로 넘깁니다. */
        void updateReturn( GameObjectManager& manager, DispatchIncident& inoutIncident );
        /** @brief 명단이 바뀌었으면 빈자리의 사람을 거점에서 내보냅니다. */
        void sendCrew( GameObjectManager& manager, DispatchIncident& inoutIncident );
        /** @brief 명단의 @p rosterIndex 자리를 맡을 @p unit 하나를 거점에 세웁니다. */
        void spawnResponder( GameObjectManager& manager, DispatchIncident& inoutIncident, const DispatchUnitDef& unit, int32 rosterIndex );
        /** @brief 사라졌거나 사건에서 멀어진 봉쇄를 빼고, 모자라면 아직 막지 않은 가까운 차로에 한 대를 세웁니다. 자리가 막혔으면 다음 주기에 다시 봅니다. */
        void updateBlocks( GameObjectManager& manager, DispatchIncident& inoutIncident, const DispatchServiceDef& service );
        /** @brief 거두기 시작합니다. 봉쇄를 풉니다. */
        void startReturn( GameObjectManager& manager, DispatchIncident& inoutIncident );
        /** @brief 봉쇄 차를 다시 달리게 하고 떠난 것으로 넘깁니다. */
        void releaseBlock( GameObjectManager& manager, const DispatchBlock& block );
        /** @brief 떠난 것 가운데 아무도 보지 않는 것을 지웁니다. 플레이어 폰이 없으면(리스폰 · 컷신) 그대로 둡니다. */
        void removeLeaving( GameObjectManager& manager );
        /** @brief 무전 한 줄을 냅니다. 말할 줄이 없거나 다른 줄을 말하는 중이면 넘어갑니다. */
        void speak( const hashed_string& serviceID, DispatchRadioEvent radioEvent );

    private:
        PROPERTY( Category = "Dispatch", DisplayName = "Dispatch Data", Tooltip = "Dispatch catalog (*.dispatch.xml)" )
        AssetRef<DispatchCatalog> _dispatchDataPath{};

        PROPERTY( Transient )
        vector<DispatchIncident> _listIncident{};
        PROPERTY( Transient )
        vector<GameObjectHandle> _listLeaving{}; ///< 일을 마친 사람 · 풀린 봉쇄 차 · 쓰러진 몸. 보이지 않을 때 지운다
        PROPERTY( Transient )
        Countdown _untilInterval{};
        PROPERTY( Transient )
        BarkState _radio{};
        PROPERTY( Transient )
        float32 _frameSeconds{ 0.0f }; ///< 이번 틱의 시간(틱 뒤 `update` 가 읽는다)
        PROPERTY( Transient )
        int32 _onSceneCount{ 0 };

        SharedAssetRef<DispatchCatalog> _pCatalog;
    };
} // namespace sw
