/**
 * @file DevFeatureRegistrySubsystem.h
 * @brief 개발 기능 DLL(매니페스트 종류 `DevFeature`)이 `SW_DEV_FEATURE` 로 등록한 붙이기 함수의 등록부입니다. 등록되면 붙이고, 빠지면 해제 토큰 묶음을 풉니다.
 * @details 개발 기반 DLL(DevTools — 등록부 · 모듈 리로드 · 파일 감시, 리로드하지 않는다)과 영역별 개발 기능 DLL(핫 리로드한다)의 이음매다.
 *          기능 DLL 은 런타임 코드를 고치지 않고 관찰자 · 데코레이터(`DecoratorSlot`) · 개발 명령으로만 붙는다(언리얼 Developer 모듈 · Gameplay Debugger 의 확장 자리).
 *          붙이기 · 풀기는 목록의 살아 있는 줄과 맞추는 한 길(`reconcile`)이다. 리로드에서 옛 이미지가 먼저 떨어지면 풀고 새 이미지가 오를 때 붙는다.
 *          목록이 같은 이름을 대체하면(새 이미지가 먼저 오르는 리로드) 옛 묶음을 풀고 새 함수로 붙고, 대체가 취소되어 옛 줄이 돌아오면 옛 함수로 다시 붙는다.
 *          매니페스트에서 빼 모듈이 올라오지 않으면 등록이 없어 아무것도 붙지 않는다.
 *          붙이기는 엔진 서비스가 선 동안(`setEngineRunning`)만 한다. 정적 구성은 기능이 실행 파일에 링크되어 반사 초기화 중에 등록되므로, 그때는 적어 두고 엔진이 선 뒤 붙인다.
 *          엔진을 내리기 전에는 모두 풀어 되돌릴 일이 살아 있는 서비스를 본다.
 *          스레드: 등록 · 빼기 · 붙이기는 게임 스레드(모듈 로드 · 리로드 · 프레임 훅)에서 온다. 붙이기 · 풀기는 잠금 밖에서 부른다(다른 등록부를 부른다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/DecoratorSlot.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/MemoryTag.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Subsystem/Subsystem.h"

#include "Dev/Tools/DevToolsAPI.h"
#include "Dev/Tools/Feature/DevFeatureLease.h"

#include "Engine/Base/Module/ModuleEntryRegistrar.h"

namespace sw
{
    /**
     * @brief 개발 기능 하나의 붙이기 함수입니다. 붙인 것(구독 · 되돌릴 일)을 @p lease 에 쥐여 준다. 떼기는 묶음이 한다.
     * @return 붙이지 못했으면 이유를 알리고 false 입니다 — 그때까지 쥐인 것은 바로 풀린다.
     */
    using DevFeatureAttachFunction = bool ( * )( DevFeatureLease& lease );

    /** @brief 개발 기능 하나의 등록 줄입니다. 문자열은 등록한 이미지(기능 DLL)의 정적 저장소에 있습니다. */
    struct DevFeatureRegistration
    {
        const utf8*              _pName;   ///< 기능 이름(대소문자 무시, 로그 · 감시 값에 나온다)
        DevFeatureAttachFunction _pAttach; ///< 붙이기 함수
    };

    /**
     * @class IDevFeatureProbe
     * @brief 견본 개발 기능이 데코레이터 칸(`DecoratorSlot`)으로 감싸 보는 시험 대상입니다. 감시 값 `DevFeature.ProbeLayers` 가 읽을 때마다 `get` 으로 묻는다.
     * @details shortcut: 견본의 데코레이터 대상은 DevTools 안의 시험 칸이다, 검증 RHI 장치(NEXT 마절)가 첫 런타임 주인을 세우면 그쪽으로 옮긴다.
     */
    class IDevFeatureProbe
    {
    public:
        virtual ~IDevFeatureProbe() = default;
        /** @brief 감싼 겹 수입니다. 바탕은 0, 데코레이터는 안쪽에 1 을 더한다. */
        virtual uint32 getLayerCount() const = 0;
    };

    /**
     * @class DevFeatureRegistrySubsystem
     * @brief 올라온 개발 기능의 목록과 붙은 기능마다의 해제 토큰 묶음입니다(프로세스 범위 — DevTools 의 모듈 서브시스템).
     */
    class SW_DEV_TOOLS_API DevFeatureRegistrySubsystem final : public Subsystem
    {
    public:
        static constexpr MemoryTag   kSubsystemMemoryTag = MemoryTag::EngineMisc;
        static constexpr const utf8* kSubsystemName      = "DevFeatureRegistrySubsystem";

        DevFeatureRegistrySubsystem();
        ~DevFeatureRegistrySubsystem() override;

        SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
        /** @brief 붙은 기능을 모두 풉니다(기능 DLL 이 내려가며 떼지 못한 채 종료하는 길). 그 뒤 빼기는 남은 기능을 다시 붙이지 않는다. */
        void        shutdownSubsystem() override { setEngineRunning( false ); }
        const utf8* getSubsystemName() const override { return kSubsystemName; }

        /** @brief 개발 기능을 올립니다. 엔진이 돌면 바로 붙인다. 이름이 비었거나 같은 이름이 이미 있으면 알리고 false 입니다. */
        [[nodiscard]] bool registerEntry( const DevFeatureRegistration* pRegistration );
        /** @brief 개발 기능을 빼고, 붙어 있었으면 풉니다(없으면 할 일이 없다). */
        void unregisterEntry( const DevFeatureRegistration* pRegistration );
        /** @brief 엔진 서비스가 선 뒤(true) · 내리기 전(false)에 개발 도구 호스트가 부릅니다. true 면 올라온 기능을 붙이고, false 면 모두 풀되 등록은 둔다. */
        void setEngineRunning( bool bRunning );

        /** @brief 이름(대소문자 무시)의 기능이 붙어 있으면 true 입니다. */
        bool isAttached( string_view name ) const;
        /** @brief 붙어 있는 기능 수입니다. */
        size_t getAttachedCount() const;
        /** @brief 붙은 기능들이 쥔 해제 토큰 수의 합입니다(떨어지면 0 이 되어야 한다 — 시나리오 감시 값). */
        size_t getHeldTokenCount() const;
        /** @brief 프로세스가 시작한 뒤 붙이기에 성공한 횟수입니다. 줄지 않으므로 리로드로 다시 붙었는지 본다. */
        uint64 getAttachTotal() const;

        /** @brief 견본 기능이 감싸는 시험 칸입니다(`IDevFeatureProbe` 의 shortcut). 게임 스레드에서만 쓴다. */
        DecoratorSlot<IDevFeatureProbe>& getProbeSlot() { return _probe; }
        /** @brief 시험 칸의 지금 사슬이 감싼 겹 수입니다(읽을 때마다 `get` 으로 묻는다). */
        uint32 getProbeLayerCount() const { return _probe.get().getLayerCount(); }
        /** @brief 시험 칸의 사슬을 다시 짓습니다. 개발 도구 호스트가 프레임 시작(게임 스레드)에 부른다. */
        void applyAtFrameBoundary() { (void)_probe.applyAtFrameBoundary(); }

    private:
        /** @brief 붙은 기능 하나입니다. 붙이기가 졌으면 묶음이 비어 있고 다시 붙이지 않는다(같은 등록으로 되풀이해 지지 않게). */
        struct Attached
        {
            const DevFeatureRegistration* _pRegistration;
            unique_ptr<DevFeatureLease>   _pLease;
            uint8                         _bSucceeded : 1;
        };

        /** @brief 목록의 살아 있는 줄과 붙은 기능을 맞춥니다. 목록에 없는 기능은 풀고, 붙지 않은 줄은 붙인다(엔진이 돌지 않으면 풀기만 한다). */
        void reconcile();

        /** @brief 시험 칸의 바탕입니다(겹 0). */
        struct ProbeBase final : IDevFeatureProbe
        {
            uint32 getLayerCount() const override { return 0; }
        };

    private:
        mutable mutex                                                _mutex;
        RegistrationList<const DevFeatureRegistration> _registration SW_GUARDED_BY( _mutex ); ///< 이름 필수, 대소문자 무시
        vector<Attached> _listAttached                               SW_GUARDED_BY( _mutex );
        uint64 _attachTotal                                          SW_GUARDED_BY( _mutex ); ///< `getAttachTotal`
        ProbeBase                                                    _probeBase;
        DecoratorSlot<IDevFeatureProbe>                              _probe; ///< `_probeBase` 를 감싼다(바탕보다 먼저 사라진다)
        /** @brief 엔진 서비스가 섰다(`_mutex` 아래에서 읽고 쓴다). 꺼진 동안의 등록은 적어만 두고, 내린 뒤 기능 DLL 이 떨어지며 부른 맞추기도 다시 붙이지 않는다. */
        uint8 _bEngineRunning : 1;
    };

    /** @brief `SW_DEV_FEATURE` 이 두는 정적 등록자입니다. 기능 DLL 을 올릴 때 붙고 내리기 전에 떨어진다(`ModuleEntryRegistrar`). */
    using DevFeatureRegistrar = ModuleEntryRegistrar<DevFeatureRegistrySubsystem, const DevFeatureRegistration*>;
} // namespace sw

/**
 * @brief 개발 기능의 붙이기 함수를 기능 DLL 의 `.cpp` 에서 등록합니다(`namespace sw` 안, 함수 밖). 개발 구성만 짓는 DLL 이라 배포 분기가 없다.
 * @param name    기능 이름(식별자). 글로 바꿔 등록 이름으로 쓰고 변수 이름에도 붙인다
 * @param pAttach `bool( DevFeatureLease& )` 붙이기 함수
 */
#define SW_DEV_FEATURE( name, pAttach )                                                           \
    static const ::sw::DevFeatureRegistration sw_devFeatureRegistration_##name{ #name, pAttach }; \
    static ::sw::DevFeatureRegistrar          sw_devFeatureRegistrar_##name                       \
    {                                                                                             \
        &sw_devFeatureRegistration_##name                                                         \
    }
