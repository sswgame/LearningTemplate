/**
 * @file IGroundBoxSource.h
 * @brief 땅 위에 보일 사각형(짓기 커서 · 끌기 상자)을 내는 리플렉션 인터페이스입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Math/Math.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class IGroundBoxSource
     * @brief 지금 땅 위에 보일 사각형 읽기 계약입니다(`PROPERTY( Interface = IGroundBoxSource )`). `GroundBoxViewComponent` 가 디렉터 오브젝트에서 찾습니다.
     */
    REFLECT( Interface, Category = "Strategy", DisplayName = "Ground Box Source", Tooltip = "Contract of the input component that shows a box on the ground (build cursor, drag select)" )
    struct SW_KIT_BASE_CLIENT_API IGroundBoxSource
    {
        REFLECT_BODY();

        /** @brief 병렬 틱 중 남이 읽어도 됩니다. 구현은 입력 컴포넌트라 틱 뒤에만 씁니다. */
        static constexpr bool kTickReadSafe = true;

        virtual ~IGroundBoxSource() = default;

        /** @brief 보일 사각형이 있으면 true 이고 XZ 평면의 중심과 크기(m, 절대 자리)를 채웁니다. */
        [[nodiscard]] virtual bool tryGetGroundBox( float2& outCenter, float2& outSize ) const = 0;
    };

    /** @brief 주인 @p TOwner 의 공개 `tryGetGroundBox` 로 계약을 넘기는 포트입니다. 주인은 `PROPERTY( Interface = IGroundBoxSource )` 를 붙인 `GroundBoxPort<TOwner> _port{ *this };` 를 둔다. */
    template <typename TOwner>
    struct GroundBoxPort final : IGroundBoxSource
    {
        explicit GroundBoxPort( TOwner& owner ) noexcept
            : _owner{ owner }
        {
        }

        [[nodiscard]] bool tryGetGroundBox( float2& outCenter, float2& outSize ) const override { return _owner->tryGetGroundBox( outCenter, outSize ); }

    private:
        InterfacePortOwner<TOwner> _owner;
    };
} // namespace sw
