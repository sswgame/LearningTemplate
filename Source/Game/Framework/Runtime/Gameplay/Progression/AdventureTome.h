/**
 * @file AdventureTome.h
 * @brief 모험 도감의 한 지역입니다. 수집품 하나는 통계 하나(`Counter`)이고, 지역의 모은 수는 그 통계들에서 다시 세어 지역 통계(`Max`)에 올립니다. 지역 업적이 그 문턱을 봅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    class PlayerStats;

    /** @brief 도감의 한 칸입니다. 씬의 수집품(`CollectibleComponent`)이 값을 줍니다. */
    struct AdventureTomeEntry
    {
        hashed_string _statID{}; ///< 주웠는지를 적는 통계
        string        _name{};
    };
} // namespace sw

namespace sw
{
    /**
     * @struct AdventureTome
     * @brief 지역의 칸 목록입니다. 저장은 통계가 합니다(같은 사실을 따로 적지 않는다). 로스트아크의 모험의 서 자리입니다.
     */
    struct SW_GAME_API AdventureTome
    {
        vector<AdventureTomeEntry> _listEntry{};

        /** @brief 이미 주운 수집품이면 true 입니다. */
        static bool isFound( const PlayerStats& stats, const hashed_string& entryStatID );
        /** @brief 지역에서 주운 수입니다. */
        uint32 countFound( const PlayerStats& stats ) const;
        /** @brief 처음 주운 것이면 적고 지역 통계를 올리고 true 입니다. 이미 주웠거나 통계 정의가 없으면 false 입니다. */
        [[nodiscard]] bool record( PlayerStats& stats, const hashed_string& entryStatID, const hashed_string& regionStatID ) const;
        /** @brief 도감 한 쪽의 글입니다. 못 찾은 것은 이름을 가립니다. */
        string composePage( const PlayerStats& stats, string_view regionName ) const;
    };
} // namespace sw
