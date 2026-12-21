#pragma once
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureVitals.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

namespace sw
{
    /** @brief `AdventureVitals` 의 테스트 전용 읽기 창구입니다. 운영 코드가 부르지 않는 읽기는 접근자 대신 반사 칸(`PROPERTY`)으로 읽는다. */
    struct AdventureVitalsTestAccess
    {
        static constexpr const utf8* kSettingsField = "_settings"; ///< `PROPERTY( Transient )`
        static constexpr const utf8* kHealthField   = "_health";   ///< `PROPERTY( RuntimeState )`
        static constexpr const utf8* kStaminaField  = "_stamina";  ///< `PROPERTY( RuntimeState )`

        static const AdventureVitalsRules& getSettings( const AdventureVitals& vitals ) { return test::ReflectedFieldRead::readReference<AdventureVitalsRules>( vitals, kSettingsField ); }
        static const HealthStateMachine&   getHealth( const AdventureVitals& vitals ) { return test::ReflectedFieldRead::readReference<HealthStateMachine>( vitals, kHealthField ); }
        static const RegenGauge&           getStamina( const AdventureVitals& vitals ) { return test::ReflectedFieldRead::readReference<RegenGauge>( vitals, kStaminaField ); }
        static bool                        isDead( const AdventureVitals& vitals ) { return getHealth( vitals ).isDead(); }
    };
} // namespace sw
