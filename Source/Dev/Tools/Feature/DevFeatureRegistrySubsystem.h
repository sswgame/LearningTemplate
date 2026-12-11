/**
 * @file DevFeatureRegistrySubsystem.h
 * @brief 개발 기능 DLL(매니페스트 종류 `DevFeature`)이 `SW_DEV_FEATURE` 로 등록한 붙이기 함수의 등록부입니다. 등록되면 붙이고, 빠지면 해제 토큰 묶음을 풉니다.
 * @details 개발 기반 DLL(DevTools — 등록부 · 모듈 리로드 · 파일 감시, 리로드하지 않는다)과 영역별 개발 기능 DLL(핫 리로드한다)의 이음매다.
 *          기능 DLL 은 런타임 코드를 고치지 않고 관찰자 · 데코레이터(`DecoratorSlot`) · 개발 명령으로만 붙는다(언리얼 Developer 모듈 · Gameplay Debugger 의 확장 자리).
 *          붙이기 · 풀기는 목록의 살아 있는 줄과 맞추는 한 길(`reconcile`)이다. 리로드에서 옛 이미지가 먼저 떨어지면 풀고 새 이미지가 오를 때 붙는다.
 *          목록이 같은 이름을 대체하면(새 이미지가 먼저 오르는 리로드) 옛 묶음을 풀고 새 함수로 붙고, 대체가 취소되어 옛 줄이 돌아오면 옛 함수로 다시 붙는다.
 *          매니페스트에서 빼 모듈이 올라오지 않으면 등록이 없어 아무것도 붙지 않는다.
 *          스레드: 등록 · 빼기는 모듈을 올리고 내리는 스레드에서, 조회는 게임 스레드에서 온다. 붙이기 · 풀기는 잠금 밖에서 부른다(다른 등록부를 부른다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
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
        /** @brief 붙은 기능을 모두 풉니다(기능 DLL 이 내려가며 떼지 못한 채 종료하는 길). */
        void        shutdownSubsystem() override;
        const utf8* getSubsystemName() const override { return kSubsystemName; }

        /** @brief 개발 기능을 올리고 붙입니다. 이름이 비었거나 같은 이름이 이미 있으면(리로드 대체가 아니면) 알리고 false 입니다. */
        [[nodiscard]] bool registerEntry( const DevFeatureRegistration* pRegistration );
        /** @brief 개발 기능을 빼고, 붙어 있었으면 풉니다(없으면 할 일이 없다). */
        void unregisterEntry( const DevFeatureRegistration* pRegistration );

        /** @brief 이름(대소문자 무시)의 기능이 붙어 있으면 true 입니다. */
        bool isAttached( string_view name ) const;
        /** @brief 붙어 있는 기능 수입니다. */
        size_t getAttachedCount() const;
        /** @brief 붙은 기능들이 쥔 해제 토큰 수의 합입니다(떨어지면 0 이 되어야 한다 — 시나리오 감시 값). */
        size_t getHeldTokenCount() const;

    private:
        /** @brief 붙은 기능 하나입니다. 붙이기가 졌으면 묶음이 비어 있고 다시 붙이지 않는다(같은 등록으로 되풀이해 지지 않게). */
        struct Attached
        {
            const DevFeatureRegistration* _pRegistration;
            unique_ptr<DevFeatureLease>   _pLease;
            uint8                         _bSucceeded : 1;
        };

        /** @brief 목록의 살아 있는 줄과 붙은 기능을 맞춥니다. 목록에 없는 기능은 풀고, 붙지 않은 줄은 붙인다(내린 뒤에는 풀기만 한다). */
        void reconcile();

    private:
        mutable mutex                                                _mutex;
        RegistrationList<const DevFeatureRegistration> _registration SW_GUARDED_BY( _mutex ); ///< 이름 필수, 대소문자 무시
        vector<Attached> _listAttached                               SW_GUARDED_BY( _mutex );
        /** @brief 내렸다(`_mutex` 아래에서 읽고 쓴다). 그 뒤 기능 DLL 이 떨어지며 부른 맞추기가 남은 줄을 다시 붙이지 않는다(붙이기가 찾는 서브시스템이 이미 내려갔다). */
        uint8 _bShutDown : 1;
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
