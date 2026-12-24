/**
 * @file StoryRoster.h
 * @brief 플레이어 캐릭터 여럿의 챕터 진행 · 전환(캐릭터마다 따로 저장)과 파티 대화입니다(테일즈위버 · 옥토패스).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Gameplay/Progression/LiveProgress.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 주인공 하나의 챕터 순서입니다. */
    REFLECT()
    struct SW_GAME_API StoryCharacterDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        vector<hashed_string> _listChapter{};
    };
} // namespace sw

namespace sw
{
    /** @brief 파티 대화 하나입니다. 참가자가 모두 파티에 있고 챕터를 모두 마쳤으면 한 번 나옵니다. */
    REFLECT()
    struct SW_GAME_API PartyChatDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        vector<hashed_string> _listMember{};
        PROPERTY()
        vector<hashed_string> _listChapter{};
    };
} // namespace sw

namespace sw
{
    /** @brief `StoryRoster` 의 데이터입니다. */
    REFLECT()
    struct SW_GAME_API StoryRules
    {
        REFLECT_BODY();

        PROPERTY()
        vector<StoryCharacterDef> _listCharacter{};
        PROPERTY()
        vector<PartyChatDef> _listChat{};

        const StoryCharacterDef* findCharacter( const hashed_string& id ) const;
    };
} // namespace sw

namespace sw
{
    /** @brief 주인공들의 진행 상태입니다. */
    REFLECT()
    class SW_GAME_API StoryRoster
    {
    public:
        REFLECT_BODY();

        /** @brief 조종하는 주인공을 바꿉니다. 모르는 주인공이면 false 입니다. */
        [[nodiscard]] bool switchTo( const StoryRules& rules, const hashed_string& characterID );
        /** @brief 지금 주인공의 다음 챕터를 마치고 그 id 를 돌려줍니다(주인공이 없거나 다 마쳤으면 빈 값). */
        [[nodiscard]] optional<hashed_string> completeChapter( const StoryRules& rules );
        int32                                 getCompletedCount( const hashed_string& characterID ) const { return NamedCount::get( _listProgress, characterID ); }
        bool                                  isChapterDone( const StoryRules& rules, const hashed_string& chapterID ) const;
        /** @brief 지금 파티로 볼 수 있는 아직 안 본 첫 대화를 본 것으로 적고 돌려줍니다. */
        [[nodiscard]] optional<hashed_string> playPartyChat( const StoryRules& rules, const vector<hashed_string>& listParty );
        const hashed_string&                  getCurrent() const { return _current; }

    private:
        PROPERTY( RuntimeState )
        vector<NamedCount> _listProgress{}; ///< 주인공 id → 마친 챕터 수
        PROPERTY( RuntimeState )
        vector<hashed_string> _listSeenChat{};
        PROPERTY( RuntimeState )
        hashed_string _current{};
    };
} // namespace sw
