/**
 * @file TelekinesisComponent.h
 * @brief 앞쪽의 물체를 밀거나 당깁니다(스타워즈 포스 밀기 · 당기기). 몸이 있는 것(강체 · 캐릭터)에 속도를 줍니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Radians.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /**
     * @class TelekinesisComponent
     * @brief 태그를 가진 것 중 원뿔 안의 것을 밀거나 당깁니다.
     */
    REFLECT( Category = "Combat", DisplayName = "Force Power", Tooltip = "Pushes or pulls tagged bodies in a forward cone" )
    class SW_GAME_API TelekinesisComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( TelekinesisComponent );

        explicit TelekinesisComponent( GameObject& owner );
        ~TelekinesisComponent() override = default;

        /** @brief 밀어냅니다. 움직인 것이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Combat", DevCommand )
        bool push() { return apply( 1.0f ); }
        /** @brief 당깁니다. 움직인 것이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Combat", DevCommand )
        bool pull() { return apply( -1.0f ); }

    private:
        friend struct TelekinesisComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        bool apply( float32 sign );
        /** @brief 원뿔(@p forward, 반각 코사인 @p cosHalf, 거리 @p range) 안의 @p target 이 바깥으로 밀려나는 속도입니다. 밖이면 nullopt 입니다. */
        static optional<float3> computePushVelocity( const float3& origin, const float3& forward, const float3& target, float32 range, float32 cosHalf, float32 speed );

    private:
        PROPERTY( Category = "Force", DisplayName = "Range", Min = 0.0, Units = m )
        float32 _range{ 6.0f };
        PROPERTY( Category = "Force", DisplayName = "Half Angle", Min = 0.0, Max = 180.0, Tooltip = "Half angle of the cone in degrees" )
        Radians _halfAngle{ Radians::fromDegrees( 45.0f ) };
        PROPERTY( Category = "Force", DisplayName = "Speed", Min = 0.0, Units = "m/s" )
        float32 _speed{ 8.0f };
        PROPERTY( Category = "Force", DisplayName = "Target Tags" )
        TagContainer _targetTags{};

        PROPERTY( RuntimeState, Watch = "Force.Moved", Tooltip = "Bodies moved so far" )
        int32 _movedCount{ 0 };
        PROPERTY( NoSave )
        vector<GameObject*> _listTagged{};
    };
} // namespace sw
