#pragma once
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureVitals.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

namespace sw
{
    /** @brief `AdventureVitals` 의 테스트 전용 읽기 창구입니다. 운영 코드가 부르지 않는 읽기는 접근자 대신 반사 칸(`PROPERTY`)으로 읽는다. */
    struct AdventureVitalsTestAccess
    {
        static constexpr const utf8* kGetMaxHealthQuarters = "getMaxHealthQuarters";

        static constexpr const utf8* kSettingsField = "_settings"; ///< `PROPERTY( NoSave )`
        static constexpr const utf8* kHealthField   = "_health";   ///< `PROPERTY( RuntimeState )`
        static constexpr const utf8* kNeedsField    = "_needs";       ///< `PROPERTY( RuntimeState )`
        static constexpr const utf8* kCatalogField  = "_needCatalog"; ///< `PROPERTY( NoSave )`

        static const AdventureVitalsRules& getSettings( const AdventureVitals& vitals ) { return test::ReflectedFieldRead::readReference<AdventureVitalsRules>( vitals, kSettingsField ); }
        static const HealthStateMachine&   getHealth( const AdventureVitals& vitals ) { return test::ReflectedFieldRead::readReference<HealthStateMachine>( vitals, kHealthField ); }
        static const NeedSet&              getNeeds( const AdventureVitals& vitals ) { return test::ReflectedFieldRead::readReference<NeedSet>( vitals, kNeedsField ); }
        static const NeedCatalog&          getNeedCatalog( const AdventureVitals& vitals ) { return test::ReflectedFieldRead::readReference<NeedCatalog>( vitals, kCatalogField ); }
        static float32                     getStamina( const AdventureVitals& vitals ) { return vitals.getStamina(); }
        static float32                     getStaminaMax( const AdventureVitals& vitals ) { return vitals.getStaminaMax(); }
        static bool                        isExhausted( const AdventureVitals& vitals ) { return vitals.isStaminaExhausted(); }
        static float32                     getMagic( const AdventureVitals& vitals ) { return getNeeds( vitals ).getValue( "magic" ); }
        static float32                     getMagicMax( const AdventureVitals& vitals ) { return getNeeds( vitals ).getMax( getNeedCatalog( vitals ), "magic" ); }
        /** @brief 수치 묶음을 직접 고칩니다(읽기 검사에 틀린 바이트를 만들 때 · 마력을 쓸 때). */
        static NeedSet& editNeeds( AdventureVitals& vitals ) { return test::ReflectedFieldRead::edit<NeedSet>( vitals, kNeedsField ); }
        static bool     isDead( const AdventureVitals& vitals ) { return getHealth( vitals ).isDead(); }
        static int32    getMaxHealthQuarters( const AdventureVitals& self ) { return test::ReflectedMethod<int32()>::call( self, kGetMaxHealthQuarters ); }
    };
} // namespace sw
