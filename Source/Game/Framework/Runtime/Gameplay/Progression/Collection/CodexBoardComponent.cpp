/**
 * @file CodexBoardComponent.cpp
 * @brief 마을의 모험 도감 게시판입니다. 플레이어가 다가서면 그 지역의 모은 수와 찾은 이름을 자막으로 보입니다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Interface/ISubtitleSink.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Collection/CollectibleComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Collection/CollectionCodex.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class CodexBoardComponent
     * @brief 목록은 씬의 `CollectibleComponent` 에서, 찾은 여부는 플레이어 통계에서 읽습니다. 통계가 없는 호스트에서는 아무것도 하지 않습니다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Adventure Tome Board", Tooltip = "Shows the adventure tome page of one region when the player comes close" )
    class CodexBoardComponent : public TriggerComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( CodexBoardComponent );

        explicit CodexBoardComponent( GameObject& owner );
        ~CodexBoardComponent() override = default;

    protected:
        [[nodiscard]] bool onVolumeActivated( const GameObject& activator ) override;

    private:
        PROPERTY( Required, Category = "Tome", DisplayName = "Region Stat", Tooltip = "Max stat of the region this board lists" )
        hashed_string _regionStatID{};
        PROPERTY( Category = "Tome", DisplayName = "Region Name", Tooltip = "Region name shown at the head of the page", Meta = "Localizable" )
        string _regionName{};
        PROPERTY( NoSave, ReadOnly, Watch = "Tome.Found", Tooltip = "Collectibles found, as of the last shown page" )
        uint32 _foundCount{ 0 };
        PROPERTY( NoSave, ReadOnly, Watch = "Tome.PagesShown", Tooltip = "Times the page was shown this run" )
        uint32 _shownCount{ 0 };
    };

    CodexBoardComponent::CodexBoardComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Local )
    {
    }

    bool CodexBoardComponent::onVolumeActivated( const GameObject& /*activator*/ )
    {
        const PlayerStatsSubsystem* const pSubsystem = GameInstanceSubsystem::findSubsystem<PlayerStatsSubsystem>();
        GameObjectManager* const          pManager   = findMutableManager();
        const bool                        bNoStats   = pSubsystem == nullptr || pSubsystem->isActive() == false;
        if ( bNoStats || pManager == nullptr )
            return false;
        CollectionCodex tome;
        CollectibleComponent::collectRegion( *pManager, _regionStatID, tome );
        const PlayerStats& stats = pSubsystem->requireStats();
        _foundCount              = tome.countFound( stats );
        ++_shownCount;
        // 쪽 글은 풀지 않은 현지화 메시지다 — 자막은 그릴 때 풀고, 로그는 지금 문화권으로 풀어 찍는다.
        const string page = tome.composePage( stats, _regionName );
        SW_LOG_INFO_ID( "CollectionCodex.Shown", "모험 도감: %#", LocalizedText::resolveNow( page ).c_str() );
        if ( ISubtitleSink* const pSubtitles = GameInstanceSubsystem::findSubsystem<ISubtitleSink>() )
            (void)pSubtitles->postSubtitle( CollectionCodex::getSpeakerKey(), page, Duration::zero() );
        return true;
    }
} // namespace sw

#include "CodexBoardComponent.cpp.gen.inl"
