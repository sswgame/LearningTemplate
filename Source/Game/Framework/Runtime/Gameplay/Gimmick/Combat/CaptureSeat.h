/**
 * @file CaptureSeat.h
 * @brief 붙잡는 힘장이 쥔 것 하나(`CaptureSeat`)의 궤도 계산입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 놓을 때의 방향입니다. */
    ENUM()
    enum class CaptureReleaseMode : uint8
    {
        Tangent = 0, ///< 궤도를 돌던 접선
        Aim,         ///< 힘장 소유자가 보는 앞
        Return,      ///< 들어온 쪽으로 되돌려 보낸다
        Burst,       ///< 가운데에서 밖으로(모은 것을 한 번에 발산)
        Count,
    };

    struct CaptureSeat;

    /**
     * @struct CaptureReleaseModeInfo
     * @brief 놓는 방식 하나의 성질입니다. 방식을 더하면 `get` 의 표에 한 줄을 더한다(빠지면 컴파일이 멈춘다).
     */
    struct SW_GAME_API CaptureReleaseModeInfo
    {
        using DirectionFunction = float3 ( * )( const CaptureSeat& seat, const float3& center, const float3& aim );

        DirectionFunction _pComputeDirection;   ///< 놓는 방향(정규화 전). 길이가 없으면 조준 방향을 쓴다
        bool              _bKeepsOrbitVelocity; ///< 궤도를 돌던 속도가 있으면 크기째 그대로 넘긴다
        bool              _bHoming;             ///< 놓은 탄을 유도한다. 유도하지 않는 방식은 흩어지는 것이 뜻이다
        bool              _bRadialImpulse;      ///< 놓을 때 가운데에서 밖으로 미는 힘을 먼지 · 천에 함께 준다

        static const CaptureReleaseModeInfo& get( CaptureReleaseMode mode );
    };

    /**
     * @struct CaptureSeat
     * @brief 힘장이 쥔 것 하나의 궤도 상태입니다. 궤도는 가운데 기준 점들을 지나는 닫힌 Catmull-Rom 곡선입니다.
     */
    REFLECT( DevReflect )
    struct SW_GAME_API CaptureSeat
    {
        REFLECT_BODY( DevReflect );
        float3  _position{};
        float3  _velocity{};         ///< 궤도를 도는 속도(접선으로 놓을 때 쓴다)
        float3  _incomingVelocity{}; ///< 붙잡힐 때의 속도(되돌려 보낼 때 쓴다)
        float3  _entryOffset{};      ///< 붙잡힌 자리와 궤도의 차이. `kEntryTime` 동안 줄여 순간이동을 막는다
        uint64  _key{ 0 };
        float32 _pathCursor{ 0.0f }; ///< 궤도 위 자리(정수부는 구간 번호)
        float32 _age{ 0.0f };        ///< 쥔 뒤 지난 초
        uint32  _sourceIndex{ 0 };   ///< 어느 `ICaptureSource` 의 것인지

        static constexpr float32 kEntryTime = 0.25f; ///< 궤도에 올라타는 시간(초). `_age` 와 같은 누적 초라 float 다

        /** @brief @p position 에 가장 가까운 궤도 점을 시작 자리로 삼습니다. */
        void seatAt( const vector<float3>& listPoint, const float3& center, const float3& position );
        /** @brief 궤도를 @p speed(m/s)로 @p deltaTime 만큼 돌고 `_position` · `_velocity` 를 고칩니다. */
        void advance( const vector<float3>& listPoint, const float3& center, float32 speed, float32 deltaTime );
        /** @brief 놓는 속도입니다. 접선 방식은 곡선의 속도 그대로, 나머지는 크기 @p speed 이고 방향이 없으면 @p aim 입니다. */
        float3 computeReleaseVelocity( CaptureReleaseMode mode, const float3& center, const float3& aim, float32 speed ) const;

    private:
        /** @brief 궤도 @p listPoint 의 @p cursor 자리입니다. 점이 없으면 0 입니다. */
        FUNCTION( TestCallable )
        static float3 samplePath( const vector<float3>& listPoint, float32 cursor );
    };
} // namespace sw
