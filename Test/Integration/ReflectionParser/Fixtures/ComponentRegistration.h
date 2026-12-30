// EXPECT-GEN: .withAddComponent( &::sw::GameObject::addComponentForReflection<Self> )
// EXPECT-GEN: static ::sw::TickBatchAutoRegister s_sw_fixture_PlainRegistrationComponent_tickBatch{ ::sw::TickBatchOf<sw::fixture::PlainRegistrationComponent>::makeDeclaredTickEntry() }
// EXPECT-GEN: static ::sw::TickBatchAutoRegister s_sw_fixture_MainRegistrationComponent_tickBatch{ ::sw::TickBatchOf<sw::fixture::MainRegistrationComponent>::makeTickEntry( ::sw::TickMode::Main ) }
// EXPECT-NOT-GEN: s_sw_fixture_AbstractRegistrationComponent_tickBatch
// EXPECT-NOT-GEN: TickBatchRegistrySubsystem::Entry
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 컴포넌트 등록 줄은 엔진 함수 하나를 부른다. 추상 형식은 만들 수 없고 틱도 파생이 등록해 줄이 없다.
    REFLECT( Abstract )
    class AbstractRegistrationComponent : public Component
    {
    public:
        REFLECT_BODY();
        explicit AbstractRegistrationComponent( GameObject& owner )
            : Component{ owner }
        {
        }
    };

    REFLECT()
    class PlainRegistrationComponent final : public AbstractRegistrationComponent
    {
    public:
        REFLECT_BODY();
        explicit PlainRegistrationComponent( GameObject& owner )
            : AbstractRegistrationComponent{ owner }
        {
        }
    };

    REFLECT( TickMode = Main )
    class MainRegistrationComponent final : public Component
    {
    public:
        REFLECT_BODY();
        explicit MainRegistrationComponent( GameObject& owner )
            : Component{ owner }
        {
        }

    protected:
        void onTick( TickContext& context ) override;
    };
} // namespace sw::fixture
