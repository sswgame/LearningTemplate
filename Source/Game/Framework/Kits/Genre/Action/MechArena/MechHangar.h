/**
 * @file MechHangar.h
 * @brief 플레이어의 기체 개발입니다(캡슐파이터 · 건담 배틀류의 수집 · 개발 트리). 트리에 적힌 기체는 개발해야 출격 덱에 들어갑니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/SkillTreeCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 기체 하나에 고른 도색입니다. */
    struct MechLiveryChoice
    {
        hashed_string _mechID{};
        hashed_string _liveryID{};
    };

    /**
     * @class MechHangar
     * @brief 개발 트리 하나의 상태입니다. 트리의 스킬 id 가 기체 id, `requires` 가 선행 기체, `cost` 가 개발 점수이고 랭크 1 이 보유입니다.
     * @details 트리에 없는 기체는 처음부터 보유합니다. 트리 정의는 소유하지 않습니다.
     */
    REFLECT( DevReflect )
    class SW_KIT_API MechHangar
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr StateFormatDesc kStateFormat{ "MHGR" };

        /** @brief 진행 파일의 바이트(개발 점수 · 보유 기체 id · 기체마다 고른 도색)입니다. 트리로 닿을 수 없는 배치는 거절하고 상태는 그대로입니다. */
        SW_DECLARE_STATE_IO();

        /** @brief @p pTree 로 빈 격납고를 엽니다. nullptr 이면 모든 기체를 보유합니다. */
        void initialize( const SkillTreeDef* pTree )
        {
            _state.initialize( pTree );
            _listLivery.clear();
        }
        /** @brief 기체 @p mechID 에 고른 도색 id 입니다. 고르지 않았으면 빈 이름입니다. id 가 도색 표에 있는지는 부르는 쪽이 봅니다. */
        hashed_string getLivery( const hashed_string& mechID ) const;
        /** @brief 기체 @p mechID 의 도색을 @p liveryID 로 바꿉니다. 둘 다 빈 이름이 아니어야 합니다. */
        void  setLivery( const hashed_string& mechID, const hashed_string& liveryID );
        bool  isOwned( const hashed_string& mechID ) const;
        void  earn( int32 points ) { _state.addPoints( points ); }
        int32 getPoints() const { return _state.getPoints(); }
        /** @brief 트리 순서로 지금 개발할 수 있는 첫 기체를 개발합니다. 없으면 빈 값입니다. */
        [[nodiscard]] optional<hashed_string> unlockNextMech();

    private:
        FUNCTION( TestCallable )
        SkillResult unlockMech( const hashed_string& mechID ) { return _state.rankUp( mechID, 0 ); }

    private:
        SkillTreeState           _state{};
        vector<MechLiveryChoice> _listLivery{};
    };
} // namespace sw
