#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Platform/Window/IRenderSurface.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestRHISurfaceSwap )
using namespace sw;

namespace
{
    /** @struct RHITestAccess @brief `RHI` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RHITestAccess
    {
        static constexpr const utf8* kRecreateSurfaceForSwap = "recreateSurfaceForSwap";

        static bool recreateSurfaceForSwap( IRenderSurface* pSurface, RHIBackend previousBackend, RHIBackend nextBackend ) { return test::ReflectedMethod<bool( IRenderSurface*, RHIBackend, RHIBackend )>::callStatic<RHI>( kRecreateSurfaceForSwap, pSurface, previousBackend, nextBackend ); }
    };

    /** @brief recreateSurface 호출 수를 세고 정해 둔 결과를 돌려주는 테스트 표면입니다. */
    class CountingSurface final : public sw::IRenderSurface
    {
    public:
        uint32 _recreateCount;
        uint8  _bRecreateSucceeds : 1;
        explicit CountingSurface( bool bRecreateSucceeds )
            : _recreateCount{ 0 }
            , _bRecreateSucceeds{ bRecreateSucceeds }
        {
        }

        sw::NativeSurfaceType getSurfaceType() const override { return sw::NativeSurfaceType::Win32; }
        void*                 getSurfaceHandle() const override { return nullptr; }
        void*                 findSurfaceDisplay() const override { return nullptr; }
        sw::RHILogicalExtent  getSurfaceExtent() const override { return sw::RHILogicalExtent{}; }

        [[nodiscard]] bool recreateSurface() override
        {
            ++_recreateCount;
            return _bRecreateSucceeds;
        }
    };
} // namespace

/**
 * @brief [RHISurfaceSwapTest] 창 재생성이 필요한 교체에서 재생성이 실패하면 교체가 실패한다
 * @details WGL 픽셀 포맷은 창에 한 번만 붙어, OpenGL 이 낀 교체는 창을 다시 만들어야 새 디바이스가 그 창을 쓸 수 있다.
 *          재생성 결과를 버리면 실패한 창 위에 새 디바이스를 만들고 교체가 성공한 것처럼 보인다.
 */
SW_TEST_CASE( RHISurfaceSwapTest, FailedRecreateFailsTheSwapThatNeedsIt )
{
    CountingSurface surface( false );
#if defined( SW_PLATFORM_WINDOWS )
    SW_EXPECT_FALSE( RHITestAccess::recreateSurfaceForSwap( &surface, sw::RHIBackend::DirectX12, sw::RHIBackend::OpenGL ) );
    SW_EXPECT_FALSE( RHITestAccess::recreateSurfaceForSwap( &surface, sw::RHIBackend::OpenGL, sw::RHIBackend::Vulkan ) );
    SW_EXPECT_EQUAL( 2u, surface._recreateCount );
#elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
    SW_EXPECT_TRUE( sw::RHITestAccess::recreateSurfaceForSwap( &surface, sw::RHIBackend::Vulkan, sw::RHIBackend::OpenGL ) );
    SW_EXPECT_EQUAL( 0u, surface._recreateCount );
#else
    #error "Unsupported platform"
#endif
}

/**
 * @brief [RHISurfaceSwapTest] 창 재생성이 필요 없는 교체는 표면을 건드리지 않는다
 */
SW_TEST_CASE( RHISurfaceSwapTest, SwapWithoutWindowRequirementLeavesTheSurface )
{
    CountingSurface surface( false );
    SW_EXPECT_TRUE( RHITestAccess::recreateSurfaceForSwap( &surface, sw::RHIBackend::DirectX12, sw::RHIBackend::DirectX11 ) );
    SW_EXPECT_TRUE( RHITestAccess::recreateSurfaceForSwap( &surface, sw::RHIBackend::Vulkan, sw::RHIBackend::DirectX12 ) );
    SW_EXPECT_TRUE( RHITestAccess::recreateSurfaceForSwap( nullptr, sw::RHIBackend::DirectX12, sw::RHIBackend::OpenGL ) );
    SW_EXPECT_EQUAL( 0u, surface._recreateCount );
}

SW_TEST_FILE_END()
