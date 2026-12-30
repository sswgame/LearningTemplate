#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureComponentSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureReceiverComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kGameFeatureComponentField{};
        template <>
        constexpr PrivateField<&GameFeatureComponentSubsystem::_listReceiver> kGameFeatureComponentField<struct Receiver>{};
    } // namespace

    /**
     * @struct GameFeatureComponentDevEntries
     * @brief `GameFeatureComponentSubsystem` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct GameFeatureComponentDevEntries final : DevEntryExtension<GameFeatureComponentDevEntries, GameFeatureComponentSubsystem>
    {
        REFLECT_BODY();

        /** @brief 지금 받는 쪽들에 붙어 있는 기능 컴포넌트 수입니다. */
        FUNCTION( Watch = "GameFeature.AddedComponents", Tooltip = "Components the active game features added to their receivers" )
        uint32 countAddedComponents() const
        {
            uint32 count = 0;
            for ( const GameFeatureReceiverComponent* pReceiver : kGameFeatureComponentField<Receiver>.read( getTarget() ) )
            {
                count += pReceiver->getAddedCount();
            }
            return count;
        }
    };
} // namespace sw

#include "GameFeatureComponentDevEntries.cpp.gen.inl"
