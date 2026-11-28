/**
 * @file Engine/Module/ModuleRegistrationHostSubsystem.h
 * @brief 모듈마다의 등록 상태(타입 등록자 머리 캐시 · 붙인 모듈 객체 등록자 · 모듈 서브시스템의 자식 범위)를 가진 서브시스템, 그리고 모듈이 공개한 것만 보는 조회 창구입니다.
 * @details 엔진이 서비스 범위에 둔다(`Engine::initialize`). 모듈을 올리고 내리는 길(`ModuleTypeRegistry.cpp`)의 상태는 모두 여기 있다 — 예전에는 그 파일의
 *          `ScopeOwned` 정적 맵 둘이 들었다(소유자 없는 엔진 수명 값 → 서비스 범위의 서브시스템이 소유). 모듈을 올리는 길(`engine::registerModuleTypes`)이 그 모듈의 등록자 사슬을 넘기면 고른 범위
 *          (프로세스 · 엔진)에 모듈 이름의 자식 범위를 매달아 서브시스템을 세우고, 내리는 길(`engine::unregisterModuleTypes`)이 그 자식 범위째 걷는다.
 *          Shipping 은 모듈을 내리지 않는다 — 자식 범위는 그것을 매단 범위가 사라질 때 함께 사라진다(`SubsystemCollection::destroyAll` 이 자식을 먼저 지운다).
 *          조회 창구(`ISubsystemLocator`)는 매단 자식이 공개한 칸만 본다 — 모듈에 넘기는 서비스 범위가 이것을 부모로 두어(`GameModuleManager::fillModuleSubsystemScope`)
 *          게임 모듈이 호스트 전용 서비스는 못 보고 모듈이 공개한 구현(암호 제공자 …)만 찾게 한다. 에디터 모듈의 창구(`getHostModuleLocator`)는 거기에 더해
 *          호스트 모듈에 보인다고 스스로 선언한 서브시스템(`SubsystemModuleVisibility::HostModules` — 개발 도구의 HUD · 리로드 집계 …)을 엔진 범위부터 상위로 찾는다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Foundation/expected.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemCollection.h"

namespace sw
{
    class ModuleObjectRegistrar;
    class ModuleSubsystemRegistrar;
    struct EnumRegistrar;
    struct TypeRegistrar;

    /**
     * @class ModuleRegistrationHostSubsystem
     * @brief 모듈 서브시스템의 자식 범위를 매달고 떼는 서브시스템이고, 모듈 서비스 범위의 부모가 될 조회 창구(`getMountedLocator` · `getHostModuleLocator`)를 가집니다. 스레드: 모듈을 올리고 내리는 스레드만 부른다.
     */
    class SW_API ModuleRegistrationHostSubsystem final : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다. */
        static constexpr const utf8* kSubsystemName = "ModuleRegistrationHostSubsystem";

        /**
         * @param processScope 프로세스 범위 — 범위 사슬의 뿌리입니다(엔진 기동 단계보다 오래 산다).
         * @param engineScope 엔진 범위(기동 단계)입니다.
         * @param hostMask 자식 범위의 서브시스템을 세울 호스트 종류입니다(엔진 범위와 같다).
         */
        ModuleRegistrationHostSubsystem( SubsystemCollection& processScope, SubsystemCollection& engineScope, SubsystemHostMask hostMask );

        /**
         * @brief @p pHead 사슬의 등록자를 만든 순서로 걷어, 고른 범위마다 모듈 @p moduleName 의 자식 범위를 매달고 그 서브시스템을 세웁니다.
         * @return 자식 범위의 초기화가 실패했거나 같은 모듈의 자식 범위가 이미 있으면 false 입니다(오류를 남긴다 — 그 서브시스템을 찾는 쪽은 없다는 오류로 멈춘다).
         */
        [[nodiscard]] bool mountModule( string_view moduleName, const ModuleSubsystemRegistrar* pHead );
        /** @brief 모듈 @p moduleName 의 자식 범위를 모든 범위에서 떼고 지웁니다(그 서브시스템을 종료 · 역순 소멸). 없으면 아무것도 하지 않습니다. */
        void unmountModule( string_view moduleName );

        /** @brief 모듈 하나가 마지막으로 걷은 타입 · 열거형 등록자 머리입니다(핫 리로드가 같은 모듈을 다시 올릴 때 쓴다). */
        struct HeadRecord
        {
            TypeRegistrar* _pTypeHead{ nullptr };
            EnumRegistrar* _pEnumHead{ nullptr };
        };
        /** @brief 모듈 이름 → 마지막으로 걷은 등록자 머리입니다. */
        unordered_map<string, HeadRecord>& getHeadCache() { return _mapHead; }
        /** @brief 모듈 이름 → 붙인 모듈 객체 등록자(붙인 순서)입니다. 내리기 전에 떼고 지운다. */
        unordered_map<string, vector<ModuleObjectRegistrar*>>& getAttachedObjects() { return _mapAttachedObject; }

        /**
         * @brief 이 실행의 빌드 id 입니다. 실행 파일 · 엔진 이미지와 등록자를 올린 모든 모듈 이미지를 `ModuleBuildID::foldBuildID` 로 접습니다.
         * @details 크래시 문맥(`CrashHandlerSubsystem`) · 텔레메트리 문맥 · 리플레이 머리가 이 값 하나를 쓴다. 모듈 표의 주인이 이 서브시스템이라 여기 둔다(언리얼 `FModuleManager` 가
         *          BuildId 를 대조하는 자리). 엔진 서비스가 서기 전(크래시 처리기 기동 · 단위 테스트)에는 실행 파일 · 엔진 이미지만 접는다.
         * @return 웹처럼 빌드 id 가 없는 이미지가 있으면 비어 있다. 리플레이는 기록을 거절하고, 보고(크래시 · 텔레메트리)는 빈 글로 적는다(`findThisBuildIDText`).
         */
        [[nodiscard]] static optional<uint64> findThisBuildID();
        /** @brief `findThisBuildID` 의 16 자리 16진 글입니다. 없으면 빈 글입니다. */
        static string findThisBuildIDText();
        /**
         * @brief 모듈 이미지가 오르내려 빌드 id 가 바뀌었다는 알림입니다. 빌드 id 를 적어 두는 쪽(크래시 문맥 · 텔레메트리)이 제 초기화에서 구독한다.
         * @details 모듈을 올리는 길은 다른 서브시스템의 초기화 안에서도 돈다(Reflection 이 호스트 라이브러리를 올린다) — 그 자리에서 받을 쪽을 찾으면 선언하지 않은
         *          의존이라 기동이 멈춘다. 이 호스트는 공용 범위라 기동 단계보다 먼저 서므로, 받을 쪽이 구독하고 올리는 길은 알리기만 한다.
         */
        MulticastDelegate<void()>& onModuleImagesChanged() { return _moduleImagesChanged; }
        void                       notifyModuleImagesChanged() { _moduleImagesChanged.broadcast(); }

        // Subsystem — 세울 것이 없다(자식 범위는 매단 범위가 소유한다).
        SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
        void                shutdownSubsystem() override {}
        const utf8*         getSubsystemName() const override { return kSubsystemName; }

        /** @brief 매단 자식이 공개한 칸만 보는 조회 창구입니다(게임 모듈 범위의 부모 — `GameModuleManager::fillModuleSubsystemScope`). 수명은 이 서브시스템과 같다. */
        const ISubsystemLocator& getMountedLocator() const { return _mountedLocator; }
        /**
         * @brief 매단 자식이 공개한 칸에 더해, 호스트 모듈에 보인다고 선언한 서브시스템(`SubsystemModuleVisibility::HostModules`)을 보는 조회 창구입니다(에디터 모듈 범위의 부모).
         * @details 예전에는 호스트가 개발 도구 서브시스템을 손 목록으로 에디터 범위에 빌려 걸었다 — 목록에서 빠지면 에디터가 조용히 못 찾았다(HotReloadTrackerSubsystem · assetcascade).
         */
        const ISubsystemLocator& getHostModuleLocator() const { return _hostModuleLocator; }

    private:
        /** @brief 창구가 누구의 범위 부모인지입니다(무엇을 보는지가 갈린다). */
        enum class ModuleLocatorKind : uint8
        {
            GameModules, ///< 매단 자식이 공개한 칸만
            HostModules, ///< 그것에 더해 `SubsystemModuleVisibility::HostModules` 로 선언한 서브시스템
        };

        /**
         * @class MountedLocator
         * @brief 모듈 범위의 부모가 되는 `ISubsystemLocator` 입니다(상위 범위 없음). 호스트가 그 인터페이스를 상속하지 않고 이 멤버를 내놓는다.
         */
        class MountedLocator final : public ISubsystemLocator
        {
        public:
            MountedLocator( const ModuleRegistrationHostSubsystem& owner, ModuleLocatorKind kind )
                : _owner{ owner }
                , _kind{ kind }
            {
            }

            void*                    findInScope( uint64 typeHash ) const override { return _owner.findForModule( typeHash, _kind ); }
            const ISubsystemLocator* getParentScope() const override { return nullptr; }

        private:
            const ModuleRegistrationHostSubsystem& _owner;
            ModuleLocatorKind                      _kind;
        };

    private:
        /** @brief @p scope 의 범위입니다. */
        SubsystemCollection& resolveScope( uint8 scope ) const;
        /**
         * @brief @p kind 창구의 모듈이 보는 칸에서 @p typeHash 를 찾습니다 — 매단 자식이 공개한 칸(프로세스 범위의 자식이 먼저), 호스트 모듈이면 이어서
         *        엔진 범위부터 상위로 호스트 모듈에 보인다고 선언한 서브시스템. 없으면 nullptr 입니다.
         */
        void* findForModule( uint64 typeHash, ModuleLocatorKind kind ) const;

    private:
        SubsystemCollection*                                  _pProcessScope;       ///< 프로세스 범위(엔진보다 오래 산다)
        SubsystemCollection*                                  _pEngineScope;        ///< 엔진 범위(엔진 기동 단계)
        SubsystemHostMask                                     _hostMask;            ///< 자식 서브시스템을 세울 호스트 종류
        MulticastDelegate<void()>                             _moduleImagesChanged; ///< 모듈 이미지가 오르내렸다(`notifyModuleImagesChanged`)
        unordered_map<string, HeadRecord>                     _mapHead;             ///< 모듈 이름 → 마지막으로 걷은 등록자 머리
        unordered_map<string, vector<ModuleObjectRegistrar*>> _mapAttachedObject;   ///< 모듈 이름 → 붙인 모듈 객체 등록자
        MountedLocator                                        _mountedLocator;      ///< 게임 모듈 범위의 부모(매단 자식이 공개한 칸)
        MountedLocator                                        _hostModuleLocator;   ///< 에디터 모듈 범위의 부모(공개한 칸 + 호스트 모듈에 보이는 서브시스템)
    };
} // namespace sw
