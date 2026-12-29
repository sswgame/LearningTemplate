/**
 * @file RenderExtensionRegistrySubsystem.h
 * @brief 모듈(게임 · 키트)이 렌더 스레드 확장(`IRenderExtension`)과 씬 프록시(`IExtensionSceneProxy`)를 등록하는 창구입니다.
 * @details 계약은 `IRenderExtension.h` 에 있습니다. 이 레지스트리는 다음을 맡습니다.
 *          - 등록 목록: 확장 객체(소유하지 않음), 프록시(소유함), 프록시 갱신 대기열.
 *          - flush: 등록을 푸는 길(`subscribeExtension` 구독 해제 · `removeProxy`)은 렌더 스레드의 모듈 구간(`ScopedExtensionRender`)이 끝나기를 기다린 뒤에야 목록을 바꾼다. 그래서 풀린 뒤에는 렌더 스레드가
 *            그 모듈 코드를 다시 부르지 않고, 모듈이 내려가기 전(등록 객체의 소멸자)에 프록시가 모듈 안에서 소멸한다(언리얼 Live Coding 이 모듈을 내리기 전에 렌더링을 flush 하는 것과 같다).
 *          잠금 순서는 늘 `_runMutex` → `_mutex` 입니다. 렌더 스레드는 `ScopedExtensionRender` 로 `_runMutex` 를 프레임의 모듈 구간 내내 쥐고 목록은 `_mutex` 로 잠깐만 읽습니다 —
 *          그래서 게임 스레드의 등록 · 갱신 올리기(`_mutex` 만)는 렌더 스레드를 막지 않는다.
 *          모듈 구간 안(확장 · 프록시 · 실행 콜백)에서 이 레지스트리의 등록 해제 함수를 부르면 교착합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/PassKey.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Rendering/Renderer/Extension/IRenderExtension.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 프록시 하나의 번호입니다. 0 은 등록 실패입니다. */
    using ExtensionSceneProxyID = TypedID<struct ExtensionSceneProxyIDTag, uint32>;
    /** @brief 프록시 갱신 함수입니다. 게임 스레드가 값을 캡처해 올리고, 렌더 스레드가 프레임 시작에 프록시에 적용합니다. */
    using ExtensionProxyUpdateFunction = Delegate<void( IExtensionSceneProxy& )>;

    /**
     * @class RenderExtensionRegistrySubsystem
     * @brief 엔진 서비스 범위의 서브시스템입니다. 엔진이 소유하므로 모듈이 내려가도 사라지지 않습니다.
     * @details 렌더러는 `engine::EngineScopeUtil::findSubsystem<RenderExtensionRegistrySubsystem>()`, 모듈은 `GameInstanceSubsystem::findSubsystem<RenderExtensionRegistrySubsystem>()` 로 찾습니다(아래 선택 칸, 등록은 GameVisible).
     */
    class SW_API RenderExtensionRegistrySubsystem : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다. 초기화하거나 종료할 것이 없고, 수명만 컬렉션이 정합니다. */
        SW_SUBSYSTEM_NAME( "ExtensionRenderPass", MemoryTag::RenderCPU );

        /**
         * @class ScopedExtensionRender
         * @brief 렌더 스레드가 프레임의 모듈 구간(확장 훅 → 기록 → 콜백 정리) 동안 잡는 잠금입니다. 이 구간 안에서만 모듈 코드가 불립니다.
         */
        class ScopedExtensionRender
        {
        public:
            explicit ScopedExtensionRender( RenderExtensionRegistrySubsystem& registry )
                : _deferredLog{}
                , _lock{ registry._runMutex }
            {
            }
            ScopedExtensionRender( const ScopedExtensionRender& )            = delete;
            ScopedExtensionRender& operator=( const ScopedExtensionRender& ) = delete;

        private:
            const ScopedDeferredLog _deferredLog; ///< 잠금보다 먼저 — 구간(기록 · 제출 · 모듈 코드)이 남긴 줄은 놓은 뒤에 쓴다
            scoped_lock<mutex>      _lock;
        };

        /**
         * @brief 확장 객체를 올리고 그 자리에서 패스 선언을 받은 뒤(`IRenderExtension::declarePasses`), 그 등록을 소유하는 구독을 돌려줍니다.
         * @details 객체는 소유하지 않는다(구독을 놓을 때까지 살아 있어야 한다 — 멤버라면 확장 객체를 구독보다 먼저 선언한다). 구독이 풀리면 렌더 스레드의 모듈 구간이
         *          끝나기를 기다린 뒤 뺀다(flush). 그래서 모듈이 내려갈 때 렌더 스레드에 모듈 코드가 남지 않는다.
         *          nullptr 이면 빈 구독이다. 이미 올라 있으면 겹침 오류를 남기고 빈 구독이다(먼저 받은 구독이 쥐어, 둘째가 놓아도 첫 등록이 남는다).
         */
        [[nodiscard]] Subscription subscribeExtension( IRenderExtension* pExtension );

        /** @brief 프록시를 올리고(소유권을 넘긴다) 번호를 돌려줍니다. nullptr 이면 0 입니다. 렌더 스레드는 다음 프레임부터 봅니다. */
        [[nodiscard]] ExtensionSceneProxyID addProxy( unique_ptr<IExtensionSceneProxy> pProxy );
        /** @brief 프록시를 풀고 소멸시킵니다. flush 한 뒤이므로 소멸자는 호출한 모듈 안에서 돕니다. 그 프록시에 대기 중인 갱신도 버립니다. 없는 번호면 아무것도 하지 않습니다. */
        void removeProxy( ExtensionSceneProxyID id );
        /** @brief 프록시 갱신을 올립니다. 렌더 스레드가 다음 프레임 시작에 적용합니다. 없는 번호이거나 함수가 비어 있으면 false 입니다. */
        [[nodiscard]] bool enqueueProxyUpdate( ExtensionSceneProxyID id, ExtensionProxyUpdateFunction update );

        // --- 아래는 렌더 스레드가 `ScopedExtensionRender` 안에서만 부릅니다. ---

        /** @brief 대기 중인 프록시 갱신을 올린 순서대로 적용하고 비웁니다. */
        void applyPendingProxyUpdates();
        /**
         * @brief 등록된 확장들의 선언(등록 순서)을 한 빌더로 합쳐 둡니다. 등록 · 해제가 있었을 때만 다시 합치고, 없으면 지난 것을 그대로 씁니다.
         * @details 합친 사본 안의 실행 콜백은 해제가 비우므로(`releaseExtension`) 모듈이 내려간 뒤에 남지 않는다.
         */
        void refreshDeclarations();
        /** @brief `refreshDeclarations` 가 합친 선언입니다. 해제는 `ScopedExtensionRender` 가 끝나기를 기다리므로 그 안에서는 바뀌지 않아 참조가 유효합니다. */
        [[nodiscard]] const ExtensionPassBuilder& getDeclarations() const { return _mergedDeclaration; }
        /** @brief 등록된 프록시 포인터를 번호 순서로 복사합니다(`ScopedExtensionRender` 가 살아 있는 동안 유효하다). */
        void copyProxies( vector<IExtensionSceneProxy*>& outList ) const;
        /** @brief 그릴 수 없는 모듈 패스 · 요소의 오류를 키마다 한 번만 남기게 합니다. 처음이면 true 입니다. 키는 호출한 쪽이 정한 글입니다. */
        bool recordFailureOnce( string_view key );

    private:
        /** @brief 등록된 확장 하나와 그 선언입니다. */
        struct ExtensionEntry
        {
            IRenderExtension*    _pExtension{ nullptr };
            ExtensionPassBuilder _declaration;
        };
        struct ProxyEntry
        {
            ExtensionSceneProxyID            _id{ 0 };
            unique_ptr<IExtensionSceneProxy> _pProxy;
        };
        struct PendingUpdate
        {
            ExtensionSceneProxyID        _id{ 0 };
            ExtensionProxyUpdateFunction _update;
        };

        /** @brief `subscribeExtension` 의 구독 해제입니다. 렌더 스레드의 모듈 구간이 끝나기를 기다린 뒤 뺀다(flush). 없으면 아무것도 하지 않는다. */
        void releaseExtension( IRenderExtension* pExtension );

    private:
        mutable mutex                            _runMutex;
        mutable mutex                            _mutex;
        vector<ExtensionEntry> _listExtension    SW_GUARDED_BY( _mutex );
        vector<ProxyEntry> _listProxy            SW_GUARDED_BY( _mutex );
        vector<PendingUpdate> _listPendingUpdate SW_GUARDED_BY( _mutex );
        IDAllocator<uint32> _proxyIDAllocator    SW_GUARDED_BY( _mutex );
        uint32 _declarationGeneration            SW_GUARDED_BY( _mutex ){ 0 }; ///< 등록 · 해제마다 올라 `_mergedDeclaration` 이 낡았는지 가른다
        /// 렌더 스레드가 `ScopedExtensionRender` 안에서 합치고 읽는다. 해제는 `_runMutex` 를 쥔 채 비운다.
        ExtensionPassBuilder _mergedDeclaration;
        uint32               _mergedGeneration{ 0 }; ///< `_mergedDeclaration` 을 합친 때의 `_declarationGeneration`
        LogOnce::KeySet      _failureLogged;         ///< 실패를 알린 키(`recordFailureOnce`)
        /** @brief `subscribeExtension` 이 낸 구독입니다. 맨 끝 멤버라 먼저 닫혀, 진행 중인 해제가 잠금 · 목록이 사라지기 전에 끝난다. */
        Subscription::Target<IRenderExtension> _subscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<IRenderExtension>::ReleaseFunction, &RenderExtensionRegistrySubsystem::releaseExtension, this ) };

        SW_SUBSYSTEM_SLOT( RenderExtensionRegistrySubsystem, Optional, GameVisible );
    };

    /**
     * @class ExtensionSceneProxyRegistration
     * @brief 프록시 등록 하나의 수명입니다. 만들 때 프록시를 올리고(소유권을 넘긴다) 소멸할 때 flush 하고 프록시를 소멸시킵니다.
     */
    REFLECT( DevReflect )
    class SW_API ExtensionSceneProxyRegistration
    {
    public:
        REFLECT_BODY( DevReflect );
        ExtensionSceneProxyRegistration( RenderExtensionRegistrySubsystem& registry, unique_ptr<IExtensionSceneProxy> pProxy );
        ~ExtensionSceneProxyRegistration();

        ExtensionSceneProxyRegistration( const ExtensionSceneProxyRegistration& )            = delete;
        ExtensionSceneProxyRegistration& operator=( const ExtensionSceneProxyRegistration& ) = delete;

        /** @brief 프록시 갱신을 올립니다(값을 캡처한 함수). 렌더 스레드가 다음 프레임 시작에 프록시에 적용합니다. 등록하지 못한 등록이면 false 입니다. */
        [[nodiscard]] bool update( ExtensionProxyUpdateFunction update );

    private:
        RenderExtensionRegistrySubsystem& _registry;
        PROPERTY( NoSave )
        ExtensionSceneProxyID _id;
    };
} // namespace sw
