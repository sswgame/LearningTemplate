/**
 * @file RHIRenderResource.h
 * @brief GPU 리소스를 보관하는 CPU 객체의 공통 기반입니다. 디바이스가 죽기 전에 통보를 받습니다.
 *
 * @details 언리얼의 `FRenderResource` 와 같은 구성입니다. RHI 리소스를 보관하는 객체는 태어날 때 전역 목록에 자기를 등록하고,
 *          디바이스 수명 이벤트(`IRHIDevice::shutdown` 과 소멸)가 그 목록 전체에 통보를 보냅니다. 언리얼은 여기에 더해 RHI
 *          리소스가 참조 카운트(`TRefCountPtr`)라 핸들을 가진 쪽이 있으면 리소스가 살아 있고 댕글링이 아예 불가능한데,
 *          우리 RHI 핸들은 생 `uint64` 라 그쪽은 다섯 백엔드 재작업이 필요합니다. 그래서 통보 축만 먼저 가져왔습니다.
 *
 *          이 패턴의 요점은 "죽은 뒤에 물어보지 않는다" 입니다. 디바이스가 죽기 전에 알려 주므로, 해제할 때마다
 *          "내 디바이스가 아직 살아 있나" 를 되묻는 전역 세대 번호가 필요 없습니다.
 *
 * @note 두 가지 통보를 구분합니다. 이것이 이 파일에서 가장 중요한 구분입니다.
 *       - `releaseRHI( pDevice )`: 디바이스가 아직 살아 있습니다. 자기 GPU 리소스를 제대로 돌려주고 핸들을 비웁니다.
 *       - `clearRHI( pDevice )`: 디바이스가 이미 없습니다. 돌려줄 곳이 없으니 핸들만 비웁니다(destroy 하면 해제 후 사용입니다).
 *       정상 경로는 언제나 전자입니다. 후자는 `shutdown()` 없이 사라진 디바이스에 대한 안전망입니다.
 *       다시 만드는 쪽은 `initRHI( pDevice )` 이고, 새 디바이스가 만들어진 직후 `initAllForDevice` 가 같은 목록에 통보를 보냅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    class IRHIDevice;

    /**
     * @class RHIRenderResource
     * @brief GPU 리소스를 보관하는 객체가 상속합니다. 생성 즉시 전역 목록에 등록됩니다.
     * @note 등록과 해제는 어느 스레드에서든 일어날 수 있어(메시는 게임 스레드, 업로드는 워커) 목록은 잠금으로 지킵니다.
     *       목록은 소유하지 않습니다. 수명은 각 객체의 것이고, 목록은 통보할 대상만 압니다.
     */
    class SW_API RHIRenderResource
    {
    public:
        RHIRenderResource();
        virtual ~RHIRenderResource();

        RHIRenderResource( const RHIRenderResource& )            = delete;
        RHIRenderResource& operator=( const RHIRenderResource& ) = delete;

        /**
         * @brief 살아 있는 디바이스에 GPU 리소스를 돌려주고 핸들을 비웁니다.
         * @param pDevice 이 리소스를 만들어 준 디바이스. 아직 유효합니다.
         */
        virtual void releaseRHI( IRHIDevice* pDevice ) = 0;

        /**
         * @brief 디바이스가 이미 사라졌을 때, 그 디바이스의 핸들만 비웁니다.
         * @param pDevice 사라진 디바이스. 내 것이 아니면 아무것도 하지 않아야 합니다.
         * @details GPU 메모리는 디바이스가 내려가며 함께 갔습니다. 여기서 destroy 를 부르면 해제 후 사용입니다.
         *          디바이스 주소를 받는 이유는 `releaseRHI` 와 같습니다. 테스트처럼 디바이스가 여럿 살아 있는
         *          자리에서, 남이 죽었다고 내 핸들까지 비우면 멀쩡한 리소스를 잃습니다.
         */
        virtual void clearRHI( IRHIDevice* pDevice ) = 0;

        /**
         * @brief 새 디바이스에 자기 GPU 리소스를 다시 만듭니다.
         * @details 언리얼 `FRenderResource::InitRHI` 에 해당합니다. 기본은 아무것도 하지 않습니다. 그리는 순간에
         *          알아서 다시 초기화되는 리소스는 여기서 할 일이 없습니다.
         *          이미 초기화되어 있으면 그대로 true 를 반환해야 합니다. 통보 순서는 정해져 있지 않아서, 머티리얼이
         *          먼저 복원되며 자기 텍스처를 초기화해 놓은 뒤에 그 텍스처가 이 통보를 받는 일이 실제로 일어납니다.
         */
        [[nodiscard]] virtual bool initRHI( IRHIDevice* pDevice );
        /**
         * @brief `initAllForDevice` 가 GPU 생성(`initRHI`) 앞에 워커에서 부릅니다. 디바이스 없이 할 수 있는 준비(파일 읽기 · 해석)만 합니다. 기본은 아무것도 하지 않습니다.
         * @details 서로 다른 객체로 여러 스레드에서 동시에 불린다 - 자기 상태만 쓰고 다른 리소스 · 디바이스를 만지지 않는다. 레지스트리 잠금 밖에서 불리므로 그 사이 다른 리소스가
         *          생기거나 사라질 수 있다. 다른 통보처럼 준비 중인 리소스를 다른 스레드가 파괴하면 소멸자가 단언한다(부르는 쪽이 에셋 로드 · 해제 워커를 먼저 비운다).
         *          언리얼 텍스처 스트리밍이 IO 와 GPU 생성을 나누는 것과 같다 - GPU 생성은 디바이스를 쓰는 스레드에 남는다(DX11 즉시 컨텍스트 · GL 컨텍스트).
         *          백엔드 교체 · 디바이스 복구 시간이 콘텐츠(텍스처 수)에 비례해 늘지 않게 하는 구조다.
         */
        virtual void prepareRHI() {}

        /** @brief 이 디바이스의 리소스를 보관하는 객체 전부에게 `releaseRHI` 를 보냅니다. 디바이스가 살아 있을 때 부릅니다. */
        static void releaseAllForDevice( IRHIDevice* pDevice );

        /** @brief 이 디바이스의 리소스를 보관하는 객체 전부에게 `clearRHI` 를 보냅니다. 디바이스가 이미 사라진 뒤의 안전망입니다. */
        static void clearAllForDevice( IRHIDevice* pDevice );

        /**
         * @brief 등록된 객체 전부에게 `initRHI` 를 보냅니다. 디바이스가 새로 생긴 직후에 부릅니다.
         * @return `initRHI` 가 false 를 돌려준 객체 수입니다. 0 이 아니면 새 디바이스에 없는 리소스가 있으니 부른 쪽은 그 장치로 이어 돌지 않는다.
         */
        [[nodiscard]] static uint32 initAllForDevice( IRHIDevice* pDevice );

        /**
         * @brief 지금 등록된 객체 수입니다. 엔진 종료 끝에서 0 이 아니면 그 객체가 누수된 것입니다(진단).
         * @details 저장소(버킷과 원소 배열)는 마지막 객체가 소멸할 때 스스로 돌아갑니다 — `erase` 는 원소만 지워, 기동 뒤 만든 메시 분량이 종료 누수 보고(Mesh 태그)에 남았다.
         */
        static uint32 getRegisteredCount();
    };

    /**
     * @class RHIRenderResourceListener
     * @brief 게임이 보는 객체(머티리얼 · 머티리얼 인스턴스)가 상속 대신 멤버로 쥐는 통보 수신자입니다. 받은 통보를 주인의 같은 이름 함수로 넘긴다.
     * @details 주인 헤더는 앞선 선언(`template <typename> class RHIRenderResourceListener;`)과 `unique_ptr` 만 들고, 이 헤더는 주인의 .cpp 만 include 한다 —
     *          게임 코드가 RHI 헤더를 보지 않는다(언리얼 `UMaterial` 이 `FRenderResource` 가 아니고 렌더 프록시가 통보를 받는 것과 같은 갈림).
     *          주인은 `releaseRHI` · `clearRHI` · `initRHI` 를 가진다. 주인보다 먼저 사라지도록 주인의 마지막 멤버로 둔다(소멸 중 통보가 사라진 멤버를 보지 않게).
     */
    template <typename TOwner>
    class RHIRenderResourceListener final : public RHIRenderResource
    {
    public:
        explicit RHIRenderResourceListener( TOwner& owner ) noexcept
            : _owner{ owner }
        {
        }
        void               releaseRHI( IRHIDevice* pDevice ) override { _owner.releaseRHI( pDevice ); }
        void               clearRHI( IRHIDevice* pDevice ) override { _owner.clearRHI( pDevice ); }
        [[nodiscard]] bool initRHI( IRHIDevice* pDevice ) override { return _owner.initRHI( pDevice ); }

    private:
        TOwner& _owner;
    };
} // namespace sw
