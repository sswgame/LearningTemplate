#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/Shooter3D/ShooterViewComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kShooterViewField{};
        template <>
        constexpr PrivateField<&ShooterViewComponent::_lastStrideScale> kShooterViewField<struct LastStrideScale>{};
        template <>
        constexpr PrivateField<&ShooterViewComponent::_strideAppliedCount> kShooterViewField<struct StrideAppliedCount>{};
    } // namespace

    /**
     * @struct ShooterViewDevEntries
     * @brief `ShooterViewComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ShooterViewDevEntries final : DevEntryExtension<ShooterViewDevEntries, ShooterViewComponent>
    {
        REFLECT_BODY();

        /** @brief 보폭 워핑 노드에 마지막으로 넣은 배율입니다(1 = 클립 그대로). 리그가 묶이기 전에는 없다. */
        FUNCTION( Watch = "Shooter.StrideScale", Tooltip = "Stride scale the first shooter body last gave its StrideWarping node (1 = clip as is); absent until the rig is bound" )
        optional<float32> findStrideScale() const { return kShooterViewField<StrideAppliedCount>.read( getTarget() ) != 0 ? optional<float32>( kShooterViewField<LastStrideScale>.read( getTarget() ) ) : nullopt; }
    };
} // namespace sw

#include "ShooterViewDevEntries.cpp.gen.inl"
