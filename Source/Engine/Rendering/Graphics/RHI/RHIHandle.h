/**
 * @file RHIHandle.h
 * @brief RHI 자원 핸들(버퍼, 텍스처, 힙, PSO)과 bindless 디스크립터 인덱스입니다.
 * @details 핸들 값 형식만 담는다. 핸들을 들고 다니기만 하는 헤더(머티리얼, 캔버스)가 서술체(`RHITextureDesc.h` 등)를 끌지 않게 따로 둔다.
 *          해제 · 프레임 완료 델리게이트는 `RHIFrameCompletion.h`, 버퍼 구간은 `RHIBufferSlice.h` 에 있다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Base/RHIDescriptorIndex.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

#include <cstddef>
#include <type_traits>

namespace sw
{
    class SlotHandle;

    /**
     * @brief 셰이더가 보는 자원이 텍스처인지 버퍼인지입니다 — 렌더 그래프 자원의 종류이자 bindless 번호가 속한 공간이다. 파이프라인 XML 의 `_listResource` 가 `_viewable` 로 적는다.
     * @details DX12 는 두 공간이 힙 하나를 나눠 쓰고, 나머지 백엔드는 공간마다 번호가 따로다. 언리얼 RDG 의 `FRDGViewableResource` 자리다.
     */
    ENUM()
    enum class RHIViewableType : uint8
    {
        Texture = 0, ///< 텍스처(bindless 는 `registerBindlessTexture` 가 준 SRV 번호)
        Buffer,      ///< 버퍼(bindless 는 `registerBindlessBufferSRV` 가 준 구조 버퍼 SRV · 상수 버퍼 번호)
    };

    /**
     * @class RHIHandle
     * @brief 자원 종류(@p Tag)마다 다른 64비트 핸들 값 형식입니다. 크기 · 복사 비용은 `uint64` 와 같다.
     * @details 예전에는 핸들이 모두 `uint64` 별칭이라 텍스처 핸들을 버퍼 자리에, 개수 · 인덱스를 핸들 자리에 넘겨도 컴파일됐다.
     *          지금은 종류 사이 · 정수와 핸들 사이에 암묵 변환이 없다. 정수에서 만들 때는 명시(`RHIBufferHandle{ packed }`)로만,
     *          값을 꺼낼 때는 `getPacked()` 로만 한다(백엔드 핸들 표 · 메모리 추적 키 · 로그).
     *          무효 값은 0 하나다 — 기본 생성 · 리터럴 0 · `nullptr` 가 모두 무효이고(포인터의 널 상수와 같은 규칙), 변수에 든 정수는 들어오지 못한다.
     *          언리얼 `FRHIResource*` · Godot `RID` 가 종류별 형식으로 같은 일을 막는다.
     */
    template <typename Tag>
    class RHIHandle
    {
    public:
        constexpr RHIHandle() noexcept = default;
        /** @brief 무효 핸들입니다. 리터럴 0 과 `nullptr` 만 이 길로 들어온다(널 포인터 상수 규칙) — 변수에 든 정수는 아래 명시 생성자를 거친다. */
        constexpr RHIHandle( std::nullptr_t ) noexcept {} // NOLINT(misc-explicit-constructor) — `handle = nullptr` · `return nullptr` 가 이 형식의 무효 값 표기다(포인터의 널 상수와 같은 규칙)
        /** @brief packed 값에서 핸들을 만듭니다. 명시로만 부른다 — 핸들 표 · 테스트가 쓴다. */
        template <typename Int, std::enable_if_t<std::is_integral_v<Int> && std::is_same_v<Int, bool> == false, int> = 0>
        constexpr explicit RHIHandle( Int packed ) noexcept
            : _packed{ static_cast<uint64>( packed ) }
        {
        }

        // 칸 핸들 형식을 템플릿 인자로 미뤄, 핸들만 드는 헤더가 `SlotHandle.h` 를 끌지 않게 한다(전방 선언으로 충분하다).
        /** @brief 백엔드 핸들 표의 칸 핸들에서 만듭니다(`SlotHandleTable` 의 핸들 형식 계약). */
        template <typename TSlot>
        static constexpr RHIHandle fromSlot( TSlot slot ) noexcept
        {
            static_assert( std::is_same_v<TSlot, SlotHandle>, "RHIHandle::fromSlot takes a SlotHandle" );
            return RHIHandle{ slot.getPacked() };
        }
        /** @brief 백엔드 핸들 표의 칸 핸들(칸 번호 · 세대)입니다. 드로우마다 불리므로 비트 나누기만 한다. */
        template <typename TSlot = SlotHandle>
        [[nodiscard]] constexpr TSlot getSlot() const noexcept
        {
            return TSlot::fromPacked( _packed );
        }
        /** @brief packed 값(백엔드 핸들 표의 index | generation)입니다. */
        [[nodiscard]] constexpr uint64 getPacked() const noexcept { return _packed; }
        /** @brief 0 이 아니면 true 입니다(살아 있는지는 장치가 안다). */
        [[nodiscard]] constexpr bool isValid() const noexcept { return _packed != 0; }
        constexpr explicit           operator bool() const noexcept { return _packed != 0; }
        /** @brief 해시 컨테이너 키로 쓸 때의 해시입니다(`DefaultHash` 가 부른다). */
        [[nodiscard]] constexpr uint64 computeHash() const noexcept { return _packed; }

        friend constexpr bool operator==( RHIHandle lhs, RHIHandle rhs ) noexcept { return lhs._packed == rhs._packed; }
        friend constexpr bool operator!=( RHIHandle lhs, RHIHandle rhs ) noexcept { return lhs._packed != rhs._packed; }
        friend constexpr bool operator<( RHIHandle lhs, RHIHandle rhs ) noexcept { return lhs._packed < rhs._packed; }

    private:
        uint64 _packed{ 0 };
    };

    class IRHIDevice;

    /**
     * @struct RHIOwnerUtil
     * @brief 핸들 하나를 든 소유자(`RHIGeometryBuffer` · `RHIPipelineState`)의 "놓기" 와 "앞 자원을 놓고 다시 만들기" 몸통입니다.
     * @details 놓기가 만들기보다 먼저여야(실패하면 빈 채로 둔다) 해서 만들기 호출은 람다로 받는다. 소유자는 `release( IRHIDevice* )` 와 `isValid()` 를 가져야 한다.
     */
    struct RHIOwnerUtil
    {
        /** @brief @p owner 의 앞 자원을 놓고 @p slot 을 @p make 가 돌려준 핸들로 채웁니다. 만들었으면 true 입니다. */
        template <typename Owner, typename Handle, typename Make>
        [[nodiscard]] static bool recreate( Owner& owner, Handle& slot, IRHIDevice& device, Make&& make )
        {
            owner.release( &device );
            slot = make();
            return owner.isValid();
        }

        /** @brief @p slot 의 핸들을 @p pDevice 에 놓고 비웁니다. 장치가 없으면 비우기만 합니다. 장치 형식은 여기서 전방 선언뿐이라 템플릿으로 받는다. */
        template <typename Device, typename Handle>
        static void release( Device* pDevice, Handle& slot )
        {
            if ( pDevice != nullptr && slot != nullptr )
                pDevice->releaseHandle( slot );
            slot = nullptr;
        }
    };

    struct RHIBufferHandleTag;
    struct RHITextureHandleTag;
    struct RHITransientHeapHandleTag;
    struct RHIPipelineStateHandleTag;

    /** @brief GPU 버퍼 리소스의 64비트 핸들입니다. */
    using RHIBufferHandle = RHIHandle<RHIBufferHandleTag>;

    /** @brief GPU 텍스처 리소스의 64비트 핸들입니다. 0 은 무효다 — 텍스처를 받는 RHI 호출(렌더 패스 컬러 타깃 · 전이 · 블릿)은 0 을 오류로 알리고 버린다. */
    using RHITextureHandle = RHIHandle<RHITextureHandleTag>;

    /**
     * @brief 스왑체인 백버퍼를 가리키는 전용 텍스처 핸들입니다 — 렌더 패스 컬러 타깃 · 전이 · 블릿이 받는다. 어느 핸들 표도 이 값을 내지 않는다(칸 번호 · 세대 모두 최댓값).
     * @details 예전에는 0 이 "없음" 과 "백버퍼" 를 겸해, 선언하지 않은 그래프 접근 · 만들지 못한 첨부의 0 이 화면 그리기로 읽혔다. 언리얼은 뷰포트 백버퍼를
     *          `FRHIViewport::GetBackBuffer` 의 텍스처 객체로, Godot 은 화면 프레임버퍼를 따로 받는다 — 여기서는 핸들 값 하나로 따로 둔다.
     *          어느 스왑체인인지는 `RHIRenderPassInfo::_pSwapChain` 이 정한다(nullptr 이면 메인 창).
     */
    inline constexpr RHITextureHandle kRHIBackBufferTexture{ ~uint64{ 0 } };

    /** @brief 텍스처를 겹쳐 놓는 힙의 64비트 핸들입니다(`IRHIDevice::createTransientHeap`). 0 은 없음이다. */
    using RHITransientHeapHandle = RHIHandle<RHITransientHeapHandleTag>;

    /** @brief 파이프라인 상태 객체(PSO)의 64비트 핸들입니다. */
    using RHIPipelineStateHandle = RHIHandle<RHIPipelineStateHandleTag>;

    /**
     * @brief 텍스처 핸들과 그 bindless SRV 번호 한 벌입니다. 값만 들고 놓지 않는다(소유하는 칸은 `RHITextureSlot`).
     * @details 패스 이름표의 등록(`FrameResourceRegistry`), 스트리밍이 물린 옛 자원(`Texture2D::finishStreamIn`), 모양이 바뀐 글리프 아틀라스 페이지가 쓴다.
     *          놓을 때는 SRV 를 먼저 등록 해제하고 핸들을 놓는다.
     */
    struct RHIBindlessTexture
    {
        RHITextureHandle   _handle{ 0 };
        RHITextureSRVIndex _srv{ kInvalidDescriptorIndex };
    };
} // namespace sw
