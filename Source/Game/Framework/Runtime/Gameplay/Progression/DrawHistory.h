/**
 * @file DrawHistory.h
 * @brief 뽑기와 천장, 중복 돌파, 장비 무작위 부옵션 굴림입니다(확률 표시 함수 포함).
 * @details shortcut: 굴림은 결정적 규칙일 뿐이라 온라인 게임은 서버가 이 형식을 들고 굴려야 한다. 유료 뽑기를 붙일 때 게임산업법 확률 공개 · 등급 심의를 먼저 확인한다(유료 결제는 붙이지 않는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Gameplay/Progression/LiveProgress.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 뽑기 목록의 한 줄입니다. */
    REFLECT()
    struct SW_GAME_API DrawEntryDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY( Min = 1 )
        int32 _weight{ 1 };
        PROPERTY()
        bool _bTop{ false }; ///< 천장이 보장하는 최고 등급 NOLINT(sw-bool-flag): 데이터 집합체다
    };
} // namespace sw

namespace sw
{
    /** @brief 뽑기 배너 하나입니다. */
    REFLECT()
    struct SW_GAME_API DrawBannerDef
    {
        REFLECT_BODY();

        PROPERTY()
        vector<DrawEntryDef> _listEntry{};
        PROPERTY( Min = 0 )
        int32 _pityCount{ 0 }; ///< 이 횟수째에는 최고 등급이 나온다(0 은 천장 없음)
        PROPERTY( Min = 0 )
        int32 _maxBreakthrough{ 6 };

        /** @brief 천장을 빼고 한 번에 @p id 가 나올 확률(0..1)입니다. 게임이 그대로 보여 줍니다. */
        float32 computeChance( const hashed_string& id ) const;
    };
} // namespace sw

namespace sw
{
    /** @brief 한 계정의 뽑기 상태입니다. */
    REFLECT()
    class SW_GAME_API DrawHistory
    {
    public:
        REFLECT_BODY();

        void setSeed( uint32 seed ) { _random.setSeed( seed ); }
        /** @brief 한 번 뽑습니다. 목록이 비었으면 빈 값입니다. */
        [[nodiscard]] optional<hashed_string> draw( const DrawBannerDef& banner );
        /** @brief 중복 획득으로 오른 돌파 단계입니다(첫 획득은 0). */
        int32 getBreakthrough( const DrawBannerDef& banner, const hashed_string& id ) const;
        int32 getOwnedCount( const hashed_string& id ) const { return NamedCount::get( _listOwned, id ); }
        int32 getSinceTop() const { return _sinceTop; }

    private:
        PROPERTY( RuntimeState )
        vector<NamedCount> _listOwned{};
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _sinceTop{ 0 };
    };
} // namespace sw

namespace sw
{
    /** @brief 굴려 붙은 부옵션 하나입니다. */
    REFLECT()
    struct SW_GAME_API RolledOption
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        int32 _value{ 0 };
    };
} // namespace sw

namespace sw
{
    /** @brief 장비 부옵션 하나의 범위와 가중치, 그리고 재설정입니다. */
    REFLECT()
    struct SW_GAME_API ItemOptionDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY( Min = 1 )
        int32 _weight{ 1 };
        PROPERTY()
        int32 _min{ 1 };
        PROPERTY()
        int32 _max{ 1 };

        /** @brief 첫 줄에 @p id 가 붙을 확률(0..1)입니다. 게임이 재설정 창에 보여 줍니다. */
        static float32 computeChance( const vector<ItemOptionDef>& listDef, const hashed_string& id );
        /**
         * @brief 앞의 @p lockedCount 줄은 두고 나머지를 다시 굴려 @p count 줄로 만듭니다. 한 장비에 같은 옵션은 두 번 붙지 않습니다.
         */
        static void reroll( const vector<ItemOptionDef>& listDef, int32 count, int32 lockedCount, DeterministicRandom32& random, vector<RolledOption>& inoutList );
    };
} // namespace sw
