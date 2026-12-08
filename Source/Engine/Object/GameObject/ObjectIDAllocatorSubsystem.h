/**
 * @file ObjectIDAllocatorSubsystem.h
 * @brief 오브젝트 id 와 컴포넌트 id 를 내는 번호 공간입니다. 엔진 범위가 하나 들고 그 엔진의 모든 씬 · 오브젝트 매니저가 같이 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

namespace sw
{
    /**
     * @class ObjectIDAllocatorSubsystem
     * @brief 오브젝트 id(`GameObject::getObjectID`) · 컴포넌트 id(`Component::getComponentID`)의 발급기입니다(서비스 범위의 서브시스템 — 등록 줄).
     * @details 씬을 넘어 옮긴 오브젝트(`SceneSubsystem::markPersistent`) · 편집 씬에서 플레이 씬으로 복사한 오브젝트 · 세이브에서 되살린 오브젝트가 같은 id 를 유지하려면
     *          한 엔진의 매니저들이 한 공간을 나눠야 한다 — 그래서 매니저가 아니라 엔진 범위가 든다(`SceneEngineSubsystems::_pObjectIDAllocator` 로 내려간다).
     *          예전에는 프로세스 정적 카운터였다 — 엔진을 다시 세우거나 테스트가 엔진을 여러 번 세우면 번호가 이어져, 같은 입력에서 다른 id 가 나왔다. 엔진 범위면 엔진마다
     *          1 부터라 같은 입력이 같은 id 를 낸다. 엔진 없이 만든 매니저(테스트)는 자기 공간을 든다(`GameObjectManager`). 언리얼 `GUObjectArray`(객체 번호 공간)가
     *          엔진 코어에 하나인 자리를 엔진 범위 서비스로 둔다. id 를 직접 정해 되살릴 때는 `reserve…` 가 공간을 그 뒤로 밀어 앞으로의 발급과 겹치지 않게 한다.
     *          워커(비동기 씬 로드)에서도 발급하므로 원자값이다.
     */
    class SW_API ObjectIDAllocatorSubsystem final : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다. */
        static constexpr const utf8* kSubsystemName = "ObjectIDAllocatorSubsystem";

        ObjectIDAllocatorSubsystem();

        // Subsystem — 세울 것이 없다.
        SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
        void                shutdownSubsystem() override {}
        const utf8*         getSubsystemName() const override { return kSubsystemName; }

        /** @brief 새 오브젝트 id 입니다(0 은 쓰지 않는다). */
        uint64 allocateObjectID() { return _objectIDs.allocate(); }
        /** @brief 다음에 낼 오브젝트 id 입니다(내지 않는다). 이 값보다 크거나 같은 id 는 읽은 뒤에 생긴 오브젝트다 — 활성자 볼륨의 나타남 판정이 쓴다. */
        uint64 peekNextObjectID() const { return _objectIDs.getNextValue(); }
        /** @brief 정해 둔 오브젝트 id(세이브 · 복사본)를 쓰겠다고 알립니다. 공간을 그 뒤로 밀고 @p objectID 를 그대로 돌려줍니다. */
        uint64 reserveObjectID( uint64 objectID );
        /** @brief 새 컴포넌트 id 입니다(0 은 쓰지 않는다). */
        uint64 allocateComponentID() { return _componentIDs.allocate(); }
        /** @brief 정해 둔 컴포넌트 id(상태 복원)를 쓰겠다고 알립니다. 공간을 그 뒤로 밀고 @p componentID 를 그대로 돌려줍니다. */
        uint64 reserveComponentID( uint64 componentID );

        /**
         * @brief 오브젝트 번호 이름(`Bullet_7`)이 이름 풀에 새로 넣은 문자열 수입니다. 번호 이름의 상한(`GameObjectRegistry::hasNameInternRoom`)은 풀 전체 사용량이 아니라 이 몫을 본다.
         * @details 풀 전체를 보면 에셋 경로 · 태그가 풀을 채웠을 때 오브젝트 스폰이 멈춰 엉뚱한 쪽이 치명 오류를 낸다. 번호 이름을 만드는 레지스트리들이 같은 몫을 세도록 id 공간과 함께 둔다.
         */
        uint32 getObjectNameInternCount() const { return _objectNameInternCount.load( std::memory_order_relaxed ); }
        /** @brief 번호 이름 하나를 풀에 새로 넣었다고 셉니다. */
        void recordObjectNameIntern() { _objectNameInternCount.fetch_add( 1, std::memory_order_relaxed ); }

    private:
        IDAllocator<uint64, IDPolicy::AtomicMonotonic> _objectIDs;             ///< 오브젝트 id 공간
        IDAllocator<uint64, IDPolicy::AtomicMonotonic> _componentIDs;          ///< 컴포넌트 id 공간
        atomic<uint32>                                 _objectNameInternCount; ///< `getObjectNameInternCount`

        SW_SUBSYSTEM_SLOT( ObjectIDAllocatorSubsystem, Required );
    };
} // namespace sw
