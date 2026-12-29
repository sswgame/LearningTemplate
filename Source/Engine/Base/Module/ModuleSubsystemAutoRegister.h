/**
 * @file ModuleSubsystemAutoRegister.h
 * @brief 모듈 이미지가 범위가 서기 전에(정적 초기화) 미리 적어 두는 서브시스템 등록입니다 — 모듈을 올릴 때 그 모듈의 자식 범위에 서고, 내리기 전에 함께 걷힙니다.
 * @details 언리얼은 모듈이 올라오면 그 모듈의 `UEngineSubsystem` · `UGameInstanceSubsystem` 클래스를 훑어 컬렉션에 더하고, 내릴 때 뺀다. 여기서는 클래스 순회 대신
 *          링크 때 목록(`getChain`)에 달린 등록자를 모듈을 올린 쪽(`engine::ModuleRegistrationUtil::registerModuleTypes`)이 걷어 `ModuleRegistrationHostSubsystem` 에 넘긴다 — 타입 ·
 *          모듈 객체 등록자와 같은 사슬(`ModuleAutoRegisterHeads`)이다. 서브시스템은 고른 범위(`ModuleSubsystemScope`) 아래 모듈 이름의 자식 범위에 서고,
 *          등록이 공개한 타입(`SubsystemCollection::publish`)만 그 범위의 조회에 보인다. 그래서 낮은 층(엔진)이 높은 층(GameFramework)의 구현을 함수 칸 · 정적 객체 없이
 *          인터페이스로 찾는다. Godot 의 엔진 싱글턴 등록(`Engine::add_singleton`)과 달리 이름이 아니라 타입으로 찾고, 모듈이 내려가면 자식 범위째 사라져 남는 칸이 없다.
 *          스레드: 모듈을 올리고 내리는 스레드만 부른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Log/FatalFormat.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationChain.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 모듈 서브시스템이 설 범위입니다. 모듈 이름의 자식 범위가 이 범위에 매달린다. */
    ENUM()
    enum class ModuleSubsystemScope : uint8
    {
        Process,      ///< 프로세스 범위 — 범위 사슬의 뿌리(호스트가 넘긴 호스트 범위, 호스트 범위가 없는 실행은 코어 범위). 엔진 기동 단계 · 게임 인스턴스를 다시 세워도 남는다
        Engine,       ///< 엔진 범위(기동 단계) — 엔진 기동 단계와 함께 내려간다
        GameInstance, ///< 게임 인스턴스의 범위 — 인스턴스가 설 때마다 새로 서고 인스턴스와 함께 내려간다(`ModuleRegistrationHostSubsystem::mountGameInstance`)
        Count,        ///< 끝 표식(범위의 수)이라 범위가 아니다
    };

    /**
     * @class ModuleSubsystemAutoRegister
     * @brief 이미지의 정적 객체로 두면 링크 때 목록(`getChain`)에 달리고, 모듈을 올린 쪽이 걷어 자식 범위에 서브시스템을 더합니다(`addTo`).
     * @details 직접 쓰지 말고 `SW_MODULE_SUBSYSTEM` 을 쓴다. 등록자는 이미지와 수명이 같고, 서브시스템은 자식 범위가 소유한다.
     */
    class SW_API ModuleSubsystemAutoRegister
    {
    public:
        /** @brief 아직 아무도 걷어 가지 않은 등록자들의 사슬입니다(Engine 이미지가 가집니다). 걷어 간 쪽이 비웁니다(`takeAll`). 나중에 만든 것이 앞입니다. */
        static RegistrationChain<ModuleSubsystemAutoRegister>& getChain();

        ModuleSubsystemAutoRegister( const ModuleSubsystemAutoRegister& )            = delete;
        ModuleSubsystemAutoRegister& operator=( const ModuleSubsystemAutoRegister& ) = delete;

        /** @brief 목록의 다음(먼저 만든 쪽)입니다. */
        ModuleSubsystemAutoRegister* getNext() const { return _pNext; }
        /** @brief 서브시스템이 설 범위입니다. */
        ModuleSubsystemScope getTargetScope() const { return _targetScope; }
        /** @brief 서브시스템이 도는 호스트입니다(형식의 `kSubsystemHost`). 겹치지 않는 호스트에서는 올린 쪽이 만들지 않는다 — 서지 않은 객체가 공개한 타입으로 찾히지 않게. */
        SubsystemHostMask getSubsystemHost() const { return _host; }
        /** @brief 서브시스템을 만들어 모듈의 자식 범위 @p moduleScope 에 더하고, 등록이 고른 타입으로 공개합니다. 초기화는 부른 쪽이 범위째 한다. */
        virtual void addTo( SubsystemCollection& moduleScope ) const = 0;

    protected:
        ModuleSubsystemAutoRegister( ModuleSubsystemScope targetScope, SubsystemHostMask host ) noexcept;
        ~ModuleSubsystemAutoRegister() = default;

    private:
        ModuleSubsystemAutoRegister* _pNext;
        ModuleSubsystemScope         _targetScope;
        SubsystemHostMask            _host;
    };

    /**
     * @class ModuleSubsystemRegistration
     * @brief 서브시스템 @p TSubsystem 하나의 등록입니다. 기본 생성하고 @p TPublished 타입마다 공개합니다(제 타입을 공개하려면 목록에 넣는다).
     * @details 상속하지 않은 타입은 서브시스템이 멤버로 든 부분(`getPublishedProvider()`)으로 공개한다 — 수명 짝만 맡는 서브시스템이 구현 객체를 멤버로 든다(`OpenSSLNetSecuritySubsystem`).
     */
    template <class TSubsystem, class... TPublished>
    class ModuleSubsystemRegistration final : public ModuleSubsystemAutoRegister
    {
    public:
        explicit ModuleSubsystemRegistration( ModuleSubsystemScope targetScope ) noexcept // 정적 등록자 계약(`StaticAutoRegisterSite`)
            : ModuleSubsystemAutoRegister{ targetScope, TSubsystem::kSubsystemHost }
        {
        }

        void addTo( SubsystemCollection& moduleScope ) const override
        {
            TSubsystem& subsystem  = moduleScope.addSubsystem( make_unique<TSubsystem>() );
            bool        bPublished = true;
            ( ( bPublished = publishOne<TPublished>( moduleScope, subsystem ) && bPublished ), ... ); // 첫 실패에서 끊지 않는다
            if ( bPublished == false )                                                                // 한 모듈 범위에서 같은 타입을 둘이 공개하면 등록의 잘못이다. 반쯤 공개한 채 돌지 않는다
                FatalFormat::reportFatalError( "Module subsystem '%#' could not publish every type it registered", subsystem.getSubsystemName() );
        }

    private:
        /** @brief @p TOne 을 상속했으면 서브시스템을, 아니면 서브시스템이 멤버로 든 부분을 그 타입으로 공개합니다. */
        template <class TOne>
        [[nodiscard]] static bool publishOne( SubsystemCollection& moduleScope, TSubsystem& subsystem )
        {
            if constexpr ( std::is_base_of_v<TOne, TSubsystem> )
                return moduleScope.template publish<TOne>( subsystem );
            else
                return moduleScope.template publishPart<TOne>( subsystem, subsystem.getPublishedProvider() );
        }
    };

    /**
     * @class ModuleProviderSubsystem
     * @brief 세울 일이 없는 창구 구현 @p TProvider 하나를 멤버로 들고 공개하는 모듈 서브시스템입니다(`SW_MODULE_PROVIDER`). 이름은 @p TProvider 의 `kModuleProviderName` 입니다.
     *        게임 인스턴스 상태를 들게 되면 제 서브시스템(`SW_MODULE_SUBSYSTEM`)으로 옮긴다.
     * @details 창구 구현이 `Subsystem` 과 인터페이스를 함께 상속하지 않게(다중 상속 금지 — 린트 `cpp-style`) 수명 짝을 맡는다. 세우거나 내릴 일이 있으면 제 서브시스템을 두고
     *          `getPublishedProvider` 로 구현을 낸다(`OpenSSLNetSecuritySubsystem`).
     */
    template <class TProvider>
    class ModuleProviderSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( TProvider::kModuleProviderName, MemoryTag::EngineMisc );

        /** @brief 공개할 구현입니다(`ModuleSubsystemRegistration::publishOne`). */
        TProvider& getPublishedProvider() { return _provider; }

    private:
        TProvider _provider;
    };
} // namespace sw

/**
 * @brief 서브시스템 @p TSubsystem 을 이 이미지의 모듈 서브시스템으로 등록합니다. @p targetScope 는 `ModuleSubsystemScope` 의 열거자 이름, 나머지는 공개할 타입입니다.
 *        게임 인스턴스 상태의 선언도 엔진 등록과 같이 본다(`kGameInstanceStateConsistent`). 게임 인스턴스 범위의 것은 객체가 인스턴스와 함께 사라져 비울 상태가 없으므로 보지 않는다.
 * @details 예: `SW_MODULE_SUBSYSTEM( Process, OpenSSLNetSecuritySubsystem, INetSecurityProvider );` — 프로세스 범위에 서고 `INetSecurityProvider` 로 찾힌다.
 *          .cpp 의 `namespace sw` 안(함수 밖)에 둔다 — 타입 이름을 그 이름공간에서 찾는다. 유니티 빌드가 여러 .cpp 를 합쳐도 겹치지 않게 변수 이름에 타입 이름을 붙인다.
 */
#define SW_MODULE_SUBSYSTEM( targetScope, TSubsystem, ... )                                                                                                                           \
    static_assert( ::sw::ModuleSubsystemScope::targetScope == ::sw::ModuleSubsystemScope::GameInstance || ::sw::kGameInstanceStateConsistent<TSubsystem>,                             \
                   #TSubsystem ": a subsystem with kSimulationState overrides resetGameInstanceState and findGameInstanceStateName, a subsystem without it overrides none of them" ); \
    static const ::sw::ModuleSubsystemRegistration<TSubsystem, __VA_ARGS__> sw_moduleSubsystem_##TSubsystem                                                                           \
    {                                                                                                                                                                                 \
        ::sw::ModuleSubsystemScope::targetScope                                                                                                                                       \
    }

/**
 * @brief 창구 구현 @p TProvider(서브시스템이 아니다 — 인터페이스 하나만 잇는다)를 이 이미지의 모듈 서브시스템으로 등록하고 나머지 타입으로 공개합니다(`ModuleProviderSubsystem`).
 * @details 예: `SW_MODULE_PROVIDER( Engine, HUDViewModelBinder, IHUDViewModelBinder );` — .cpp 의 `namespace sw` 안(함수 밖)에 둔다.
 */
#define SW_MODULE_PROVIDER( targetScope, TProvider, ... )                                                                               \
    static const ::sw::ModuleSubsystemRegistration<::sw::ModuleProviderSubsystem<TProvider>, __VA_ARGS__> sw_moduleProvider_##TProvider \
    {                                                                                                                                   \
        ::sw::ModuleSubsystemScope::targetScope                                                                                         \
    }
