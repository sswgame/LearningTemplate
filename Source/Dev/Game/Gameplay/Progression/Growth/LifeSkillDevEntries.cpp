#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LifeSkillComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct LifeSkillDevEntries
     * @brief `LifeSkillComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct LifeSkillDevEntries final : DevEntryExtension<LifeSkillDevEntries, LifeSkillComponent>
    {
        REFLECT_BODY();

        /** @brief 감시 값용 레벨입니다. @p skill 은 `LifeSkillType` 이름이고 모르는 이름이면 값이 없습니다. */
        FUNCTION( Watch = "Life.Level", Tooltip = "Life-skill level of the skill named key" )
        optional<int32> findLevel( const hashed_string& skill ) const
        {
            const optional<LifeSkillType> type = EnumNameCache::tryParseEnum<LifeSkillType>( skill.c_str() );
            if ( type.has_value() == false )
                return nullopt;
            return getTarget().getLevel( *type );
        }
    };
} // namespace sw

#include "LifeSkillDevEntries.cpp.gen.inl"
