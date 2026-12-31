#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Environment/Water/WaterBodyComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kWaterBodyEntryField{};
        template <>
        constexpr PrivateField<&WaterBodyComponent::_waveAmplitudeScale> kWaterBodyEntryField<struct WaveAmplitudeScale>{};
    } // namespace

    /** @struct WaterBodyDevEntries @brief 수면의 감시 값 · 개발 명령입니다. */
    REFLECT()
    struct WaterBodyDevEntries final : DevEntryExtension<WaterBodyDevEntries, WaterBodyComponent>
    {
        REFLECT_BODY();

        /** @brief 물가 원을 모두 지웁니다. 시나리오가 원이 그림에 닿는지 견줄 때 쓴다. */
        FUNCTION( DevCommand = "water.clearShore", Tooltip = "Remove the shore circles of the target's water body" )
        void clearShoreCircle() { getTarget().setShoreCircle( {} ); }
        FUNCTION( Watch = "Water.RiverPointCount", Tooltip = "River path points of the target's water body" )
        uint32 getRiverPointCount() const { return static_cast<uint32>( getTarget().getRiverPoints().size() ); }
        FUNCTION( Watch = "Water.WaveScale", Tooltip = "Runtime multiplier on the wave amplitude of the target's water body" )
        float32 getWaveAmplitudeScale() const { return kWaterBodyEntryField<WaveAmplitudeScale>.read( getTarget() ); }
    };
} // namespace sw

#include "WaterBodyDevEntries.cpp.gen.inl"
