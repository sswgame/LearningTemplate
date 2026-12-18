/**
 * @file CompressionCodecRegistrySubsystem.h
 * @brief 압축 코덱 레지스트리입니다. 등록 · 조회를 다룹니다(어느 코덱을 쓸지는 부르는 쪽이 `CompressionCodecKind` 으로 정한다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/ObserverSlot.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/unordered_map.h"
#include "Core/Delegate/SubscriptionList.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Foundation/Compression/ICompressionCodec.h"

namespace sw
{
    /**
     * @class CompressionCodecRegistrySubsystem
     * @brief 압축 코덱을 등록하고 찾는 레지스트리입니다.
     * @details 런타임에 압축 알고리즘을 등록 · 조회 · 교체할 수 있습니다.
     *
     *          소유자는 `Engine`(테스트에서는 테스트 호스트)이고, Foundation 에는 이를 가리키는 포인터 슬롯만 둡니다.
     *          `CompressionStream` 은 Foundation 에 있어서 엔진 서비스 테이블에 닿을 수 없기 때문입니다(Foundation → Engine 은 레이어
     *          역방향입니다). `Logger::registerGlobalBackend` 가 같은 문제를 푸는 방식과 같습니다(칸 하나, 토큰으로 건다).
     *
     *          소유자를 하나로 두고 슬롯이 그것을 가리키므로, 등록한 코덱(LZ4/Zstd 등)을 스트림이 실제로 씁니다.
     *          주의: 함수 지역 static 인스턴스를 따로 두면 테스트 호스트가 서비스에 등록하는 인스턴스와 스트림이 보는
     *          인스턴스가 서로 달라집니다.
     *
     *          팩(`PackReader` · `PackStreamWriter`)도 헤더의 `CompressionCodecKind` 그대로 이 레지스트리에서 코덱을 찾습니다.
     */
    class SW_API CompressionCodecRegistrySubsystem : public Subsystem
    {
    public:
        CompressionCodecRegistrySubsystem();
        /** @brief 슬롯(`getActive`)에 건 토큰은 이 레지스트리보다 먼저 풀려야 합니다(아니면 단언). */
        ~CompressionCodecRegistrySubsystem() override;

        CompressionCodecRegistrySubsystem( const CompressionCodecRegistrySubsystem& )            = delete;
        CompressionCodecRegistrySubsystem& operator=( const CompressionCodecRegistrySubsystem& ) = delete;

        /** @brief 활성 레지스트리 등록 토큰입니다. 토큰이 사라지면 슬롯이 아직 그 레지스트리일 때만 빕니다. */
        using ActiveSubscription = ObserverSlot<CompressionCodecRegistrySubsystem>::Subscription;
        /** @brief 걸린 활성 레지스트리를 범위 동안 떼어 두는 값입니다. */
        using ActiveSuspension = ObserverSlot<CompressionCodecRegistrySubsystem>::Suspension;
        /**
         * @brief 이 프로세스에서 쓸 레지스트리를 슬롯에 겁니다. 소유는 거는 쪽에 있고 토큰을 레지스트리보다 먼저 놓는다.
         * @details 슬롯은 하나라 이미 걸려 있으면 이중 등록 단언이고 빈 토큰입니다(예전 setter 는 앞 값을 말없이 덮고 nullptr 로 되돌리는 짝을 부르는 쪽이 맞췄다).
         */
        [[nodiscard]] static ActiveSubscription bindActive( CompressionCodecRegistrySubsystem* pRegistry );
        /** @brief 걸린 활성 레지스트리를 범위 동안 떼어 둡니다(테스트가 자기 레지스트리를 걸 때). 범위가 끝날 때 슬롯이 비어 있어야 한다. */
        [[nodiscard]] static ActiveSuspension suspendActive();

        /**
         * @brief 연결된 레지스트리를 반환합니다. 아직 없으면 `nullptr` 입니다.
         * @details `CompressionStream` 이 레지스트리를 따로 받지 않았을 때 여기를 봅니다. `nullptr` 이면 코덱 조회(`findCodec`)가 오류로 실패합니다.
         * @note 슬롯의 실체는 `Engine.dll`(Core · Foundation 오브젝트가 들어갑니다)에 하나뿐이라, 로드되는 모듈들도 같은 슬롯을 봅니다.
         */
        static CompressionCodecRegistrySubsystem* getActive();

        /**
         * @brief @p type 의 코덱을 찾습니다. @p pRegistry 가 없으면 활성 레지스트리(`getActive`)를 봅니다. 둘 다 없으면 오류를 남기고 nullptr, 레지스트리에 없는 종류도 nullptr 입니다.
         * @details 스트림 · 팩 · 망 봉투 · 세이브 봉투가 부른다. 내장 코덱(None · RLE)도 레지스트리가 든다. 레지스트리 없이 내장 코덱으로 대신하면 서비스 배선이 빠진 실행을 가린다.
         *          없는 코덱을 Null 로 대신하지 않는다. 그러면 헤더에는 Zstd 라 적고 압축하지 않은 페이로드를 쓰거나, 모르는 코덱 표식을 "해제" 해 체크섬에서야 걸린다.
         */
        [[nodiscard]] static shared_ptr<ICompressionCodec> findCodec( CompressionCodecKind type, const CompressionCodecRegistrySubsystem* pRegistry = nullptr );

        void initialize();
        void shutdown();

        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        static constexpr const utf8* kSubsystemName = "Compression";
        /**
         * @brief 기동 순서의 자리 — 내장 코덱을 갖추고 슬롯에 겁니다(`bindActive`, 토큰은 이 객체가 쥐고 종료 · 소멸이 놓는다). 맨 먼저 서므로 맨 나중에 소멸한다(팩을 내리는 Resource 해제까지 코덱이 산다).
         * @details 종료는 코덱을 거두지 않는다 — 등록한 쪽이 든 구독이 거둔다(`registerCodec`). 외부 라이브러리 코덱은 호스트가 기동 전에 붙인다.
         */
        SubsystemInitResult initializeSubsystem() override;
        void                shutdownSubsystem() override { _activeSubscription.reset(); }
        const utf8*         getSubsystemName() const override { return kSubsystemName; }

        /**
         * @brief 코덱을 등록하고 그 구독을 돌려줍니다. 같은 타입이 이미 있으면 교체합니다. 구독이 사라지면 거둡니다(교체된 옛 구독은 지금 등록을 지우지 않는다).
         * @details 레지스트리는 `Engine.dll` 에 있어 모듈보다 오래 산다 — 모듈이 등록한 코덱(vtable 이 모듈에 있다)은 모듈의 객체가 든 구독과 함께 빠진다.
         */
        [[nodiscard]] Subscription registerCodec( unique_ptr<ICompressionCodec> codec );

        /**
         * @brief 코덱을 찾습니다. 없으면 nullptr 입니다.
         * @details 공유 소유로 내준다. 압축하는 동안 다른 스레드가 같은 종류를 교체하거나 구독을 풀어도 받은 쪽이 쥔 코덱은 살아 있다.
         */
        [[nodiscard]] shared_ptr<ICompressionCodec> getCodec( CompressionCodecKind type ) const;
        [[nodiscard]] shared_ptr<ICompressionCodec> getCodec( string_view name ) const;

        bool isCodecRegistered( CompressionCodecKind type ) const;

    private:
        void registerBuiltinCodecs() SW_REQUIRES_LOCK( _mutex );
        /** @brief 등록 구독 @p id 가 풀렸습니다. 그 타입의 지금 등록이 이 구독이면 거둡니다. */
        void releaseSubscription( uint64 id );

    private:
        /** @brief 타입 하나의 지금 등록입니다. */
        struct CodecEntry
        {
            shared_ptr<ICompressionCodec> _pCodec;
            uint64                        _ownerID{ 0 }; ///< 지금 등록의 구독 번호(내장은 0 — 구독이 없다)
        };

        mutable mutex                                             _mutex;
        unordered_map<CompressionCodecKind, CodecEntry> _mapCodec SW_GUARDED_BY( _mutex );
        IDAllocator<uint64> _ownerIDAllocator                     SW_GUARDED_BY( _mutex );
        ActiveSubscription                                        _activeSubscription; ///< 서브시스템으로 설 때 건 활성 슬롯 등록
        /** @brief 이 객체가 내준 구독입니다. 맨 끝 멤버라 먼저 사라져 남은 구독을 무효화한다. */
        SubscriptionList<> _subscriptions{ SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &CompressionCodecRegistrySubsystem::releaseSubscription, this ) };

        SW_SUBSYSTEM_SLOT( CompressionCodecRegistrySubsystem, Required, GameVisible );
    };
} // namespace sw
