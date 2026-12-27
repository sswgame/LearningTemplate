#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureCampaign.h"

#include "Core/Log/Logger.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureRegionCatalog.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"

#include "Foundation/Reflection/ReflectTypeName.h"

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

            /** @brief 이름 전부를 한 번에 intern 해 두는 표입니다(`hashed_string` 은 intern 표 번호라 constexpr 이 못 된다. 초기화 가드는 `get` 하나). */
            struct Names
            {
                hashed_string _enter{ kEventEnter };
                hashed_string _light{ kEventLight };
                hashed_string _clear{ kEventClear };
                hashed_string _defeat{ kEventDefeat };
                hashed_string _gold{ AdventureCampaign::kRewardGold };
                hashed_string _heart{ AdventureCampaign::kRewardHeart };
                hashed_string _stamina{ AdventureCampaign::kRewardStamina };
                hashed_string _magic{ AdventureCampaign::kRewardMagic };

                static const Names& get()
                {
                    static const Names s_names{};
                    return s_names;
                }
            };
        };
    } // namespace

    AdventureCampaign::AdventureCampaign() = default;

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
            const QuestStatus status = quests.getStatus( questID );
            if ( status == QuestStatus::NotStarted || status == QuestStatus::Failed )
                (void)quests.start( questID, 0 ); // 조건(선행 퀘스트 · 재도전 정책)이 안 맞으면 다음 진입에 다시 본다
        }
        (void)quests.notify( Internal::Names::get()._enter, region._id );
        if ( region.isVisited( flags ) )
            return false;
        flags.setFlag( region._visitedFlag );
        return true;
    }

    bool AdventureCampaign::lightBeacon( const AdventureRegionDef& region, QuestLog& quests, GameFlags& flags ) const
    {
        using Internal = AdventureCampaignInternal;
        if ( region._beacon.isSet() == false || region.isBeaconLit( flags ) )
            return false;
        flags.setFlag( region._beaconFlag );
        (void)quests.notify( Internal::Names::get()._light, region._beacon._id );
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
        (void)quests.notify( Internal::Names::get()._clear, region._id );
        for ( const AdventureSpawnDef& boss : region._listBossSpawn )
        {
            (void)quests.notify( Internal::Names::get()._defeat, boss._monsterID );
        }
    }

    void AdventureCampaign::applyReward( const hashed_string& rewardID, int32 amount, Wallet& wallet, const hashed_string& currency, const utf8* pSourceID )
    {
        using Internal = AdventureCampaignInternal;
        if ( rewardID == Internal::Names::get()._gold )
        {
            wallet.add( currency, amount );
        }
        else if ( rewardID == Internal::Names::get()._heart )
        {
            for ( int32 index = 0; index < amount; ++index )
            {
                if ( _vitals.addHeartContainer() == false )
                    SW_LOG_WARNING_ID( "Adventure.HeartAtLimit", "'%#' gives a heart container, but the hearts are already at the limit", pSourceID );
            }
        }
        else if ( rewardID == Internal::Names::get()._stamina )
        {
            for ( int32 index = 0; index < amount; ++index )
            {
                if ( _vitals.addStaminaVessel() == false )
                    SW_LOG_WARNING_ID( "Adventure.StaminaAtLimit", "'%#' gives a stamina vessel, but the stamina is already at the limit", pSourceID );
            }
        }
        else if ( rewardID == Internal::Names::get()._magic )
        {
            if ( amount > 0 && _vitals.upgradeMagic() == false )
                SW_LOG_WARNING_ID( "Adventure.MagicAtLimit", "'%#' doubles the magic, but it is already doubled", pSourceID );
        }
        else
        {
            SW_LOG_WARNING_ID( "Adventure.UnknownReward", "'%#' gives '%#', which the adventure does not know (gold, heart, stamina, magic)", pSourceID, rewardID.c_str() );
        }
    }

    int32 AdventureCampaign::applyQuestEvents( const vector<QuestEvent>& listEvent, Wallet& wallet, const hashed_string& currency )
    {
        int32 completedCount = 0;
        for ( const QuestEvent& event : listEvent )
        {
            if ( event._type == QuestEvent::Type::Completed )
                ++completedCount;
            if ( event._type != QuestEvent::Type::StageEntered || event._pReward == nullptr )
                continue;
            for ( const StatValue& reward : event._pReward->_values.getValues() )
            {
                applyReward( reward._name, static_cast<int32>( reward._value ), wallet, currency, event._questID.c_str() );
            }
        }
        return completedCount;
    }
} // namespace sw
