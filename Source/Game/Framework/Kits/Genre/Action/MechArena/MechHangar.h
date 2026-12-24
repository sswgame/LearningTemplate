/**
 * @file MechHangar.h
 * @brief 플레이어의 기체 개발입니다(캡슐파이터 · 건담 배틀류의 수집 · 개발 트리). 트리에 적힌 기체는 개발해야 출격 덱에 들어갑니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Progression/SkillTreeCatalog.h"

namespace sw
{
    /**
     * @class MechHangar
     * @brief 개발 트리 하나의 상태입니다. 트리의 스킬 id 가 기체 id, `requires` 가 선행 기체, `cost` 가 개발 점수이고 랭크 1 이 보유입니다.
     * @details 트리에 없는 기체는 처음부터 보유합니다. 트리 정의는 소유하지 않습니다.
     */
    class SW_KIT_API MechHangar
    {
    public:
        static constexpr FormatDesc kStateFormat{ "MHGR" };

        /** @brief 진행 파일의 바이트(개발 점수와 보유 기체 id)입니다. 트리로 닿을 수 없는 배치는 거절하고 상태는 그대로입니다. */
        SW_DECLARE_STATE_IO();

        /** @brief @p pTree 로 빈 격납고를 엽니다. nullptr 이면 모든 기체를 보유합니다. */
        void        initialize( const SkillTreeDef* pTree ) { _state.initialize( pTree ); }
        bool        isOwned( const hashed_string& mechID ) const;
        void        earn( int32 points ) { _state.addPoints( points ); }
        int32       getPoints() const { return _state.getPoints(); }
        SkillResult develop( const hashed_string& mechID ) { return _state.rankUp( mechID, 0 ); }
        /** @brief 트리 순서로 지금 개발할 수 있는 첫 기체를 개발합니다. 없으면 빈 값입니다. */
        [[nodiscard]] optional<hashed_string> developNext();

    private:
        SkillTreeState _state{};
    };
} // namespace sw
