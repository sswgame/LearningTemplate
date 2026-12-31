/**
 * @file NPCGuild.h
 * @brief 싱글 플레이의 NPC 길드입니다(스카이림 · 몬스터 헌터의 길드: 가입, 납품 의뢰, 평판 등급, 등급 혜택). 플레이어끼리의 길드는 서버 `GuildLogic` 이 정본이다.
 * @details 등급은 평판에서 나오며(`_rankStep` 마다 한 등급, `_maxRank` 까지) 혜택은 가게 할인율 하나입니다. 의뢰 하나는 가방의 물건을 내고 평판과 보수를 받는 것입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Inventory;
    class Wallet;

    /** @brief 길드 조작의 결과입니다. */
    ENUM()
    enum class NPCGuildResult : uint8
    {
        Ok = 0,
        NotMember,
        AlreadyMember,
        NotEnoughMoney,
        MissingItem, ///< 의뢰 물건이 모자라다
        Count,
    };

    /**
     * @class NPCGuild
     * @brief 플레이어 한 사람의 길드 소속입니다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API NPCGuild
    {
    public:
        REFLECT_BODY( DevReflect );

        /** @brief 길드의 규칙입니다. */
        struct Rules
        {
            hashed_string _currency{};
            hashed_string _commissionItem{}; ///< 의뢰가 받는 물건
            int64         _joinFee{ 0 };
            int64         _commissionReward{ 0 };
            int32         _commissionCount{ 1 };
            int32         _commissionReputation{ 0 };
            int32         _rankStep{ 1 }; ///< 한 등급에 드는 평판(1 이상)
            int32         _maxRank{ 1 };
            int32         _discountPerRank{ 0 }; ///< 등급마다의 가게 할인율(%)
        };

        static constexpr StateFormatDesc kStateFormat{ "NPCG" };

        explicit NPCGuild( const Rules& rules );

        /** @brief 가입비를 내고 0 등급으로 가입합니다. */
        NPCGuildResult join( Wallet& wallet );
        /** @brief 의뢰 물건을 내고 평판 · 보수를 받습니다. 모자라면 아무것도 바뀌지 않습니다. */
        NPCGuildResult turnIn( Inventory& bag, Wallet& wallet );

        bool  isMember() const { return _bMember == SW_TRUE; }
        int32 getReputation() const { return _reputation; }
        int32 getRank() const;
        /** @brief 지금 등급의 가게 할인율(%)입니다. 가입 전에는 0 입니다. */
        int32        getDiscountPercent() const { return isMember() ? getRank() * _rules._discountPerRank : 0; }
        const Rules& getRules() const { return _rules; }

        SW_DECLARE_STATE_IO();

    private:
        Rules _rules;
        int32 _reputation;
        uint8 _bMember;
    };
} // namespace sw
