/**
 * @file ArmorLayerFragment.h
 * @brief 겹쳐 입는 옷 · 갑옷 한 겹입니다. 덮는 부위와 타격 종류별 감쇠를 아이템 조각으로 적습니다(킹덤 컴의 겹 방어).
 * @details 부위 이름은 `StrikeRules` 의 `<Part name>` 과 같은 글입니다. 겹(누비옷 · 사슬 · 판금)은 장비 칸으로 나누고, 같은 부위를 덮는 겹의 감쇠는 곱해집니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Character/Combat/StrikeState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Equipment;

    /** @brief `<Item id="mail_shirt" slot="BodyMail"><ArmorLayer parts="torso,arm" slash="0.6" pierce="0.3" blunt="0.1"/></Item>` 조각입니다. */
    REFLECT()
    struct SW_GAME_API ArmorLayerFragment
    {
        REFLECT_BODY();

        static constexpr const utf8* kFragmentName = "ArmorLayer";

        PROPERTY( Name = "parts", Required )
        vector<hashed_string> _listPart{}; ///< 덮는 부위
        PROPERTY( Min = 0.0, Max = 0.95 )
        float32 _blunt{ 0.0f };
        PROPERTY( Min = 0.0, Max = 0.95 )
        float32 _slash{ 0.0f };
        PROPERTY( Min = 0.0, Max = 0.95 )
        float32 _pierce{ 0.0f };

        /** @brief 낀(숨김이 아닌) 겹 가운데 @p part 를 덮는 것을 모두 지난 @p type 타격의 피해 배율입니다. 덮는 겹이 없으면 1 입니다. */
        static float32 computeDamageScale( const Equipment& equipment, const hashed_string& part, StrikeType type );

    private:
        /** @brief @p type 타격이 이 겹에서 줄어드는 비율입니다. */
        float32 getReduction( StrikeType type ) const;
    };
} // namespace sw
