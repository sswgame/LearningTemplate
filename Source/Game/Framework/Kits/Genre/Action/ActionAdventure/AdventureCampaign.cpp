#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureCampaign.h"

#include "Core/Log/Logger.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureRegionCatalog.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        struct AdventureCampaignInternal
        {
            static constexpr const utf8* kEventEnter  = "Enter";
            static constexpr const utf8* kEventLight  = "Light";
            static constexpr const utf8* kEventClear  = "Clear";
            static constexpr const utf8* kEventDefeat = "DefeatSpecies"; ///< 대상은 몬스터 종 id 다 — 태그로 세는 `Defeat` 와 가른다
        };
    } // namespace

    AdventureCampaign::AdventureCampaign()
        : _vitals{}
    {
    }

    bool AdventureCampaign::initialize( const AdventureVitalsRules& settings, const hashed_string& startRegion )
    {
        if ( _vitals.initialize( settings ) == false )
            return false;
        _respawnRegion = startRegion;
        return true;
    }

    bool AdventureCampaign::enterRegion( const AdventureRegionDef& region, QuestLog& quests, GameFlags& flags ) const
    {
        using Internal = AdventureCampaignInternal;
        // 받기를 먼저 한다 — 이 지역에 들어서는 것이 첫 목표인 퀘스트도 같은 진입으로 센다.
        for ( const hashed_string& questID : region._listStartQuest )
        {
            if ( quests.getStatus( questID ) == QuestStatus::NotStarted )
                (void)quests.start( questID, 0 ); // 조건(선행 퀘스트)이 안 맞으면 다음 진입에 다시 본다
        }
        static const hashed_string s_enter( Internal::kEventEnter );
        (void)quests.notify( s_enter, region._id );
        if ( flags.hasFlag( region._visitedFlag ) )
            return false;
        flags.setFlag( region._visitedFlag );
        return true;
    }

    bool AdventureCampaign::lightBeacon( const AdventureRegionDef& region, QuestLog& quests, GameFlags& flags ) const
    {
        using Internal = AdventureCampaignInternal;
        if ( region._beacon.isSet() == false || isBeaconLit( region, flags ) )
            return false;
        flags.setFlag( region._beaconFlag );
        static const hashed_string s_light( Internal::kEventLight );
        (void)quests.notify( s_light, region._beacon._id );
        return true;
    }

    bool AdventureCampaign::restAtCamp( const AdventureRegionDef& region )
    {
        if ( region._camp.isSet() == false )
            return false;
        if ( _vitals.revive() == false )
            return false;
        _respawnRegion = region._id;
        return true;
    }

    void AdventureCampaign::clearEncounter( const AdventureRegionDef& region, QuestLog& quests, GameFlags& flags ) const
    {
        using Internal = AdventureCampaignInternal;
        flags.setFlag( region._clearedFlag );
        static const hashed_string s_clear( Internal::kEventClear );
        static const hashed_string s_defeat( Internal::kEventDefeat );
        (void)quests.notify( s_clear, region._id );
        for ( const AdventureSpawnDef& boss : region._listBossSpawn )
        {
            (void)quests.notify( s_defeat, boss._monsterID );
        }
    }

    int32 AdventureCampaign::applyQuestEvents( const vector<QuestEvent>& listEvent, Wallet& wallet )
    {
        static const hashed_string s_gold( kRewardGold );
        static const hashed_string s_heart( kRewardHeart );
        int32                      completedCount = 0;
        for ( const QuestEvent& event : listEvent )
        {
            if ( event._kind == QuestEvent::Kind::Completed )
                ++completedCount;
            if ( event._kind != QuestEvent::Kind::StageEntered || event._pReward == nullptr )
                continue;
            for ( const StatValue& reward : event._pReward->_values.getValues() )
            {
                const int32 amount = static_cast<int32>( reward._value );
                if ( reward._name == s_gold )
                {
                    wallet.add( Wallet::getDefaultCurrency(), amount );
                }
                else if ( reward._name == s_heart )
                {
                    for ( int32 index = 0; index < amount; ++index )
                    {
                        if ( _vitals.addHeartContainer() == false )
                            SW_LOG_WARNING_ID( "Adventure.HeartAtLimit", "Quest '%#' gives a heart container, but the hearts are already at the limit", event._questID.c_str() );
                    }
                }
                else
                {
                    SW_LOG_WARNING_ID( "Adventure.UnknownReward", "Quest '%#' stage '%#' gives '%#', which the adventure does not know (gold, heart)", event._questID.c_str(), event._stageID.c_str(),
                                       reward._name.c_str() );
                }
            }
        }
        return completedCount;
    }

    bool AdventureCampaign::isBeaconLit( const AdventureRegionDef& region, const GameFlags& flags ) const
    {
        return flags.hasFlag( region._beaconFlag );
    }

    bool AdventureCampaign::isEncounterCleared( const AdventureRegionDef& region, const GameFlags& flags ) const
    {
        return flags.hasFlag( region._clearedFlag );
    }

    bool AdventureCampaign::isVisited( const AdventureRegionDef& region, const GameFlags& flags ) const
    {
        return flags.hasFlag( region._visitedFlag );
    }

    void AdventureCampaign::serializeState( StateIO& io )
    {
        io.reflected( *this );
        io.value( _vitals ); // 판 상태 안에 실리는 본문이다 — 끝 검사(`end`)는 바깥 디렉터가 한다
    }
} // namespace sw
