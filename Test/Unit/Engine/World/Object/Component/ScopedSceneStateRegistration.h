/**
 * @file ScopedSceneStateRegistration.h
 * @brief 테스트 동안 `SceneComponent` 에 상태 코덱을 거는 가드입니다(Tests 폴더라 배포에 없다).
 * @details 뜬 상태는 값 하나(`kStateByte`)이고, 되돌린 바이트를 `s_listRestored` 에 모은다. 만들 때와 풀 때 목록을 비운다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"

#include "Framework/TestCaseRegistration.h"

namespace sw::test
{
    class ScopedSceneStateRegistration
    {
    public:
        static constexpr uint8 kStateByte = 42;

        static inline vector<uint8> s_listRestored{};

        ScopedSceneStateRegistration()
            : _codec{ "SceneComponent", &SceneComponent::StaticType, &ScopedSceneStateRegistration::write, &ScopedSceneStateRegistration::restore }
            , _registration{}
        {
            s_listRestored.clear();
            _registration = NamedEntryRegistry<ComponentStateCodec>::subscribeEntry( &_codec );
            SW_EXPECT_TRUE( _registration.isActive() );
        }
        ~ScopedSceneStateRegistration()
        {
            _registration.reset();
            s_listRestored = vector<uint8>{};
        }
        ScopedSceneStateRegistration( const ScopedSceneStateRegistration& )            = delete;
        ScopedSceneStateRegistration& operator=( const ScopedSceneStateRegistration& ) = delete;

    private:
        static bool write( Component& /*component*/, vector<uint8>& outBytes, vector<uint64>* /*pListObjectIDRecord*/ )
        {
            outBytes.assign( 1, kStateByte );
            return true;
        }
        static void restore( Component& /*component*/, vector<uint8>&& bytes, const shared_ptr<const ObjectIDRemap>& /*pRemap*/ ) { s_listRestored.insert( s_listRestored.end(), bytes.begin(), bytes.end() ); }

    private:
        ComponentStateCodec _codec;
        Subscription        _registration; ///< 코덱 뒤에 선언해 코덱보다 먼저 풀린다
    };
} // namespace sw::test
