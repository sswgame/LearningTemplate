/**
 * @file LightBridgeComponent.h
 * @brief 빛 다리입니다(포탈 2). 방출구의 앞(+Z)으로 처음 막히는 곳까지 밟을 수 있는 판을 늘립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class LightBridgeComponent
     * @brief 같은 오브젝트의 키네마틱 강체 상자와 메시를 막히는 곳까지의 길이로 맞춥니다. 길이가 바뀔 때만 바디를 다시 짓습니다.
     * @details 켜고 끄기는 오브젝트 · 컴포넌트 활성(기믹 `Enable` 작동기)이다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Light Bridge", Tooltip = "Solid beam that reaches the first thing in front of the emitter" )
    class SW_GAME_API LightBridgeComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr float32 kResizeTolerance = 0.01f; ///< 이보다 작은 길이 변화는 바디를 다시 짓지 않는다(m)

        explicit LightBridgeComponent( GameObject& owner );
        ~LightBridgeComponent() override = default;

        void onTick( TickContext& context ) override;

    private:
        friend struct LightBridgeComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 강체 셰이프와 메시를 @p length 에 맞춥니다(게임 스레드, 틱 밖). */
        void resize( float32 length );
        /** @brief 길이 @p length 인 판의 반 크기와 방출구 기준 중심입니다. 판은 방출구에서 +Z 로 뻗습니다. */
        static void computeSlab( float32 length, float32 width, float32 thickness, float3& outHalfExtents, float3& outCenter );

    private:
        PROPERTY( Category = "Light Bridge", DisplayName = "Max Length", Min = 0.1, Units = m )
        float32 _maxLength{ 30.0f };
        PROPERTY( Category = "Light Bridge", DisplayName = "Width", Min = 0.1, Units = m )
        float32 _width{ 2.0f };
        PROPERTY( Category = "Light Bridge", DisplayName = "Thickness", Min = 0.01, Units = m )
        float32 _thickness{ 0.1f };
        PROPERTY( RuntimeState, Category = "Light Bridge", DisplayName = "Length", Tooltip = "Runtime", Units = m )
        float32 _length{ 0.0f };
        PROPERTY( Transient )
        float32 _targetLength; ///< 틱이 잰 길이(틱 뒤 `resize` 가 읽는다)
    };
} // namespace sw
