/**
 * @file EstateGameModeComponent.h
 * @brief 거점 경영 디렉터 — 거점망 · 일꾼 · 창고 · 운송 · 무역 · 생산 작업 · 지식 대화를 게임 시계와 플레이어 상태(지갑 · 가방 · 생활 레벨)에 잇는다. 규칙은 `EstateState` 다.
 * @details 게임 상태(`GameStateComponent`)를 여는 디렉터와 같은 오브젝트의 뒤에 붙인다. 시계는 읽기만 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Kits/Feature/World/Estate/EstateCatalog.h"
#include "Game/Framework/Kits/Feature/World/Estate/EstateState.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Inventory;
    class LifeSkillComponent;
    class Wallet;

    /**
     * @class EstateGameModeComponent
     * @brief 거점 경영 명령을 받고 게임 시간만큼 일꾼 · 운송 · 시세를 돌립니다.
     */
    REFLECT( Category = "Estate", DisplayName = "Estate Game Mode", Tooltip = "Runs the node network, workers, warehouses, transport, trade, works and knowledge talks" )
    class SW_KIT_API EstateGameModeComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        static constexpr StateFormatDesc kStateFormat{ "ESTM" };
        static constexpr int32           kNeverTimed = -1;

        explicit EstateGameModeComponent( GameObject& owner );
        ~EstateGameModeComponent() override;

        const EstateState& getState() const { return _state; }
        /** @brief 판이 열리기 전이면 nullptr 입니다. */
        const EstateCatalog* findCatalog() const { return _pCatalog.get(); }

        FUNCTION( Watch = "Estate.LastResult", Tooltip = "EstateResult name of the last command" )
        EstateResult getLastResult() const { return _lastResult; }
        FUNCTION( Watch = "Estate.UsedContribution", Tooltip = "Contribution points tied up in connected nodes" )
        int32 getUsedContribution() const;
        FUNCTION( Watch = "Estate.Connected", Tooltip = "1 when the node named by key is connected" )
        int32 findConnected( const hashed_string& node ) const;
        FUNCTION( Watch = "Estate.TownStock", Tooltip = "Items stored in the warehouse of the town named by key" )
        int32 findTownStock( const hashed_string& town ) const;
        FUNCTION( Watch = "Estate.Stock", Tooltip = "Count of the item named by key over all warehouses" )
        int32 findStock( const hashed_string& item ) const;
        FUNCTION( Watch = "Estate.Shipments", Tooltip = "Shipments on the road" )
        int32 getShipmentCount() const { return static_cast<int32>( _state._listShipment.size() ); }
        FUNCTION( Watch = "Estate.Affinity", Tooltip = "Affinity with the person named by key" )
        int32 findAffinity( const hashed_string& person ) const { return _state.getAffinity( person ); }
        FUNCTION( Watch = "Estate.Knows", Tooltip = "1 when the topic named by key is known" )
        int32 findKnowledge( const hashed_string& topic ) const { return _state.hasKnowledge( topic ) ? 1 : 0; }
        FUNCTION( Watch = "Estate.TalkTurns", Tooltip = "Topics left in the running talk" )
        int32 getTalkTurns() const { return _state._talkTurns; }
        FUNCTION( Watch = "Estate.WorkerStamina", Tooltip = "Stamina of the hired worker named by key" )
        optional<int32> findWorkerStamina( const hashed_string& worker ) const;

        /** @brief 개발 명령 `estate.connect <object> <node>` 입니다. 나머지 명령도 같은 꼴이며 한 일이 있으면 true 입니다. */
        FUNCTION( DevCommand = "estate.connect", Tooltip = "Connect a node with contribution points" )
        bool connectNode( const hashed_string& node );
        FUNCTION( DevCommand = "estate.disconnect", Tooltip = "Disconnect a node and get the contribution back" )
        bool disconnectNode( const hashed_string& node );
        FUNCTION( DevCommand = "estate.hire", Tooltip = "Hire a worker onto a node" )
        bool hireWorker( const hashed_string& worker, const hashed_string& node );
        FUNCTION( DevCommand = "estate.dismiss", Tooltip = "Dismiss a worker" )
        bool dismissWorker( const hashed_string& worker );
        FUNCTION( DevCommand = "estate.feed", Tooltip = "Feed a worker one food from the bag" )
        bool feedWorker( const hashed_string& worker, const hashed_string& food );
        FUNCTION( DevCommand = "estate.ship", Tooltip = "Send warehouse goods to another town" )
        bool shipGoods( const hashed_string& from, const hashed_string& to, const hashed_string& item, int32 count );
        FUNCTION( DevCommand = "estate.withdraw", Tooltip = "Take warehouse goods into the bag" )
        bool withdrawGoods( const hashed_string& town, const hashed_string& item, int32 count );
        FUNCTION( DevCommand = "estate.deposit", Tooltip = "Put bag items into a warehouse" )
        bool depositGoods( const hashed_string& town, const hashed_string& item, int32 count );
        FUNCTION( DevCommand = "estate.sell", Tooltip = "Sell warehouse trade goods in that town" )
        bool sellGoods( const hashed_string& town, const hashed_string& item, int32 count );
        FUNCTION( DevCommand = "estate.job", Tooltip = "Do a production task with bag items and energy" )
        bool runJob( const hashed_string& job );
        FUNCTION( DevCommand = "estate.talk", Tooltip = "Start a knowledge talk with a person" )
        bool startTalk( const hashed_string& person );
        FUNCTION( DevCommand = "estate.topic", Tooltip = "Bring up a known topic in the running talk" )
        bool pickTopic( const hashed_string& topic );

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateGame( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        Inventory*          findBag();
        Wallet*             findWallet();
        LifeSkillComponent* findLifeSkill();
        bool                finish( const utf8* pCommand, EstateResult result );

    private:
        PROPERTY( Category = "Data", DisplayName = "Estate Data", Tooltip = "Node network, workers, trade goods, works and talk topics" )
        AssetRef<EstateCatalog> _estateDataPath{};

        BoundAssetRef<EstateCatalog> _pCatalog;
        PROPERTY( RuntimeState )
        EstateState _state{};
        PROPERTY( RuntimeState )
        int32 _lastHour{ kNeverTimed }; ///< 마지막으로 돌린 게임 시각(시). -1 은 아직 잰 적 없음
        PROPERTY( RuntimeState )
        EstateResult _lastResult{ EstateResult::Ok };
    };
} // namespace sw
