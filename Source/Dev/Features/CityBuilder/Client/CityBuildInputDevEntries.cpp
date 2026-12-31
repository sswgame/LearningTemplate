#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Client/CityBuildInputComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kCityBuildInputField{};
        template <>
        constexpr PrivateField<&CityBuildInputComponent::_cursorTile> kCityBuildInputField<struct CursorTile>{};
    } // namespace

    /**
     * @struct CityBuildInputDevEntries
     * @brief `CityBuildInputComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 필드 하나를 그대로 보이는 감시 값은 그 형식의 필드에 있다.
     */
    REFLECT()
    struct CityBuildInputDevEntries final : DevEntryExtension<CityBuildInputDevEntries, CityBuildInputComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "City.CursorCellX", Tooltip = "Ground tile X under the pointer; absent while the pointer is off the ground" )
        optional<int32> findCursorCellX() const { return hasCursor() ? optional<int32>{ kCityBuildInputField<CursorTile>.read( getTarget() )._x } : nullopt; }
        FUNCTION( Watch = "City.CursorCellZ", Tooltip = "Ground tile Z (city row) under the pointer; absent while the pointer is off the ground" )
        optional<int32> findCursorCellZ() const { return hasCursor() ? optional<int32>{ kCityBuildInputField<CursorTile>.read( getTarget() )._y } : nullopt; }

    private:
        /** @brief 포인터가 땅 위에 있으면 true 입니다(커서 상자가 보이는 때와 같다). */
        bool hasCursor() const
        {
            float2 center;
            float2 size;
            return getTarget().tryGetGroundBox( center, size );
        }
    };
} // namespace sw

#include "CityBuildInputDevEntries.cpp.gen.inl"
