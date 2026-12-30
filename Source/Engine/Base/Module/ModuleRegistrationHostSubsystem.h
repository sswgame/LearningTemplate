/**
 * @file ModuleRegistrationHostSubsystem.h
 * @brief 모듈마다의 등록 상태(타입 등록자 머리 캐시 · 붙인 모듈 객체 등록자 · 모듈 서브시스템의 자식 범위)를 가진 서브시스템, 그리고 모듈이 공개한 것만 보는 조회 창구입니다.
 * @details 엔진이 서비스 범위에 둔다(`Engine::initialize`). 모듈을 올리고 내리는 길(`Module/ModuleAutoRegisterHeads.cpp`)의 상태는 모두 여기 있다(정적 맵을 두지 않는다).
 *          모듈을 올리는 길(`engine::ModuleRegistrationUtil::registerModuleTypes`)이 그 모듈의 등록자 사슬을 넘기면 고른 범위
 *          (프로세스 · 엔진)에 모듈 이름의 자식 범위를 매달아 서브시스템을 세우고, 내리는 길(`engine::ModuleRegistrationUtil::unregisterModuleTypes`)이 그 자식 범위째 걷는다.
 *          게임 인스턴스 범위의 등록자는 모듈이 올라와 있는 동안 들고 있다가 인스턴스가 설 때마다 그 범위에 세운다(`mountGameInstance`).
 *          Shipping 은 모듈을 내리지 않는다 — 자식 범위는 그것을 매단 범위가 사라질 때 함께 사라진다(`SubsystemCollection::destroyAll` 이 자식을 먼저 지운다).
 *          조회 창구(`ISubsystemLocator`)는 매단 자식이 공개한 칸만 본다 — 모듈에 넘기는 서비스 범위가 이것을 부모로 두어(`GameHostLoop::fillModuleSubsystemScope`)
 *          게임 모듈이 호스트 전용 서비스는 못 보고 모듈이 공개한 구현(암호 제공자 …)만 찾게 한다. 에디터 모듈의 창구(`getHostModuleLocator`)는 거기에 더해
 *          호스트 모듈에 보인다고 스스로 선언한 서브시스템(`SubsystemVisibility::HostOnly` — 개발 도구의 HUD · 리로드 집계 …)을 엔진 범위부터 상위로 찾는다.
 *          모듈이 오르내리는 단계 알림(`subscribeModulePhase`)도 여기 하나다. 모듈 타입의 인스턴스를 든 쪽(UI · 어빌리티 · 에디터 · 개발 명령 색인)이 단계마다 구독한다.
 */
#pragma once
#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/PassKey.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Registry/ModuleObjectAutoRegister.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionFwd.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ModuleSubsystemAutoRegister;
    enum class ModuleSubsystemScope : uint8;

    /**
     * @brief 모듈 하나가 오르내리며 지나는 단계입니다. 알림은 모듈을 올리고 내리는 길(`engine::ModuleRegistrationUtil::registerModuleTypes` · `engine::ModuleRegistrationUtil::unregisterModuleTypes`)이 보낸다.
     * @details 언리얼 `FModuleManager::OnModulesChanged` 가 모듈 이름과 바뀐 까닭을 함께 넘기는 자리다. 단계마다 구독 목록이 따로라 받는 쪽은 제 단계만 듣는다.
     */
    ENUM()
    enum class ModulePhase : uint8
    {
        TypesRegistered, ///< 타입 · 모듈 서브시스템 · 등록 줄이 모두 올랐다. 모듈 타입을 훑어 짓는 쪽(반사 개발 명령 · 감시 값 색인)이 이 모듈 몫을 더한다
        Unloading,       ///< 모듈을 내리기 직전이다(타입 · 코드가 아직 있다). 모듈 타입의 인스턴스를 든 쪽이 타입의 모듈 이름으로 자기 것을 놓는다
        ObjectsDetached, ///< 등록 줄을 한 차례(`ModuleObjectAutoRegister::getDetachPass`) 뗐다. 그 줄로 인스턴스를 만든 쪽이 목록의 세대 번호와 맞춰 거둔다
        ImagesChanged,   ///< 모듈 이미지가 오르거나 내려 빌드 id 가 바뀌었다. 빌드 id 를 적어 두는 쪽(텔레메트리)이 다시 적는다
        Count,
    };

    /**
     * @class ModuleRegistrationHostSubsystem
     * @brief 모듈 서브시스템의 자식 범위를 매달고 떼는 서브시스템이고, 모듈 서비스 범위의 부모가 될 조회 창구(`getMountedLocator` · `getHostModuleLocator`)를 가집니다. 스레드: 모듈을 올리고 내리는 스레드만 부른다.
     */
    class SW_API ModuleRegistrationHostSubsystem final : public Subsystem
    {
    public:
        /** @brief `ModuleRegistrationHostSubsystem::publishModulePhase` 를 부를 수 있다는 열쇠입니다. 모듈을 올리고 내리는 길(`ModuleAutoRegisterHeads.cpp`)만 물려받아 낸다. */
        class PhasePublishKey final : public PassKey
        {
            friend class PassKeyAccess<PhasePublishKey>;

        private:
            explicit PhasePublishKey() = default;
        };

        /** @brief 서브시스템 이름입니다. */
        SW_SUBSYSTEM_NAME( "ModuleRegistrationHostSubsystem", MemoryTag::EngineMisc );
        /** @brief 단계 알림의 모양입니다. 인자는 그 단계를 지나는 모듈 이름(`TypeInfo::_moduleName` 과 같은 값)입니다. */
        using ModulePhaseDelegate = Delegate<void( string_view moduleName )>;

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
        [[nodiscard]] bool mountModule( string_view moduleName, const ModuleSubsystemAutoRegister* pHead );
        /** @brief 모듈 @p moduleName 의 자식 범위를 모든 범위에서 떼고 지웁니다(그 서브시스템을 종료 · 역순 소멸). 없으면 아무것도 하지 않습니다. */
        void unmountModule( string_view moduleName );
        /**
         * @brief 올라온 모듈이 게임 인스턴스 범위로 등록한 서브시스템(`ModuleSubsystemScope::GameInstance`)을 @p gameScope 에 매달아 세웁니다. 게임 인스턴스가 기동에서 한 번 부른다.
         * @details `unmountGameInstance` 까지 올라오고 내려가는 모듈의 것도 그 범위에 더하고 뺀다.
         * @return 하나라도 초기화에 실패하면 false 입니다(오류를 남긴다). 선 것은 `unmountGameInstance` 가 걷는다.
         */
        [[nodiscard]] bool mountGameInstance( SubsystemCollection& gameScope );
        /** @brief `mountGameInstance` 가 @p gameScope 에 매단 것을 매단 역순으로 걷습니다. 매달지 않은 범위면 아무것도 하지 않습니다. */
        void unmountGameInstance( const SubsystemCollection& gameScope );

        /** @brief 모듈 하나가 마지막으로 걷은 타입 · 열거형 등록자 머리입니다(핫 리로드가 같은 모듈을 다시 올릴 때 쓴다). */
        struct HeadRecord
        {
            TypeAutoRegister* _pTypeHead{ nullptr };
            EnumAutoRegister* _pEnumHead{ nullptr };
        };
        /**
         * @brief 모듈 @p moduleName 이 새로 받은 머리 @p received 를 캐시와 합친 머리입니다. 받은 칸은 캐시를 갱신하고, 빈 칸은 캐시에 남은 것을 씁니다.
         * @details 리로드로 같은 모듈이 다시 올 때 정적 등록자를 다시 걷지 않아 머리가 비어 온다. 캐시와 인자를 합치는 자리는 이것 하나다.
         */
        HeadRecord mergeHeads( string_view moduleName, HeadRecord received );
        /** @brief 모듈 @p moduleName 의 머리 캐시를 지웁니다(모듈을 내릴 때). */
        void removeHeads( string_view moduleName )
        {
            const auto headIt = ContainerUtil::find( _mapHead, moduleName );
            if ( headIt != _mapHead.end() )
                _mapHead.erase( headIt );
        }
        /** @brief @p pHead 사슬의 등록자 가운데 @p stage 차례인 것을 만든 순서(정적 초기화 순서)로 엔진 범위에 붙이고 모듈 @p moduleName 아래 적습니다. */
        void attachObjects( string_view moduleName, ModuleObjectAutoRegister* pHead, ModuleObjectAutoRegister::AttachStage stage );
        /**
         * @brief 모듈 @p moduleName 아래 붙인 등록자 가운데 @p stage 차례인 것을 떼는 차례(`getDetachPass`)대로, 같은 차례 안에서는 붙인 역순으로 뗍니다.
         * @details 차례 하나를 뗄 때마다 `ModulePhase::ObjectsDetached` 를 알린다. 붙은 것이 없으면 알리지 않는다.
         */
        void detachObjects( string_view moduleName, ModuleObjectAutoRegister::AttachStage stage );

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
         * @brief 모듈이 단계 @p phase 를 지날 때의 알림을 받습니다. 구독이 사라지면 뗍니다. 모듈을 올리고 내리는 스레드에서만 불린다.
         * @details 받는 쪽은 모듈 이름(데이터)으로 자기 것을 고르고 코드 주소로 고르지 않는다. 모듈을 올리는 길은 다른 서브시스템의 초기화 안에서도 돈다
         *          (Reflection 이 호스트 라이브러리를 올린다). 그 자리에서 받을 쪽을 찾으면 선언하지 않은 의존이라 기동이 멈추므로, 받을 쪽이 제 초기화에서 구독하고
         *          올리는 길은 알리기만 한다. 이 호스트는 공용 범위라 기동 단계 · 모듈 범위의 구독자보다 오래 산다.
         */
        [[nodiscard]] Subscription subscribeModulePhase( ModulePhase phase, const ModulePhaseDelegate& delegate );
        /** @brief 구독자에게 모듈 @p moduleName 이 단계 @p phase 를 지났다고 알립니다. 열쇠는 모듈을 올리고 내리는 길만 낸다. */
        void publishModulePhase( const PhasePublishKey& key, ModulePhase phase, string_view moduleName );

        // Subsystem — 세울 것이 없다(자식 범위는 매단 범위가 소유한다).

        /** @brief 매단 자식이 공개한 칸만 보는 조회 창구입니다(게임 모듈 범위의 부모 — `GameHostLoop::fillModuleSubsystemScope`). 수명은 이 서브시스템과 같다. */
        const ISubsystemLocator& getMountedLocator() const { return _mountedLocator; }
        /**
         * @brief 매단 자식이 공개한 칸에 더해, 호스트 모듈에 보인다고 선언한 서브시스템(`SubsystemVisibility::HostOnly`)을 보는 조회 창구입니다(에디터 모듈 범위의 부모).
         * @details 예전에는 호스트가 개발 도구 서브시스템을 손 목록으로 에디터 범위에 빌려 걸었다 — 목록에서 빠지면 에디터가 조용히 못 찾았다(HotReloadTrackerSubsystem · asset_cascade).
         */
        const ISubsystemLocator& getHostModuleLocator() const { return _hostModuleLocator; }

    private:
        /** @brief 창구가 누구의 범위 부모인지입니다(무엇을 보는지가 갈린다). */
        ENUM()
        enum class ModuleLocatorType : uint8
        {
            GameModules, ///< 매단 자식이 공개한 칸만
            HostModules, ///< 그것에 더해 `SubsystemVisibility::HostOnly` 로 선언한 서브시스템
        };

        /**
         * @class MountedLocator
         * @brief 모듈 범위의 부모가 되는 `ISubsystemLocator` 입니다(상위 범위 없음). 호스트가 그 인터페이스를 상속하지 않고 이 멤버를 내놓는다.
         */
        class MountedLocator final : public ISubsystemLocator
        {
        public:
            MountedLocator( const ModuleRegistrationHostSubsystem& owner, ModuleLocatorType type )
                : _owner{ owner }
                , _type{ type }
            {
            }

            void*                    findInScope( uint64 typeHash ) const override { return _owner.findForModule( typeHash, _type ); }
            const ISubsystemLocator* getParentScope() const override { return nullptr; }

        private:
            const ModuleRegistrationHostSubsystem& _owner;
            ModuleLocatorType                      _type;
        };

        /** @brief 모듈 하나가 게임 인스턴스 범위로 등록한 줄입니다. 인스턴스마다 다시 세우므로 모듈이 내려갈 때까지 든다. */
        struct GameInstanceModule
        {
            string                                     _name;             ///< 모듈 이름
            vector<const ModuleSubsystemAutoRegister*> _listAutoRegister; ///< 만든 순서
        };

    private:
        /** @brief @p scope 의 범위입니다. 게임 인스턴스가 없으면 `GameInstance` 는 nullptr 입니다. */
        SubsystemCollection* findTargetScope( ModuleSubsystemScope scope ) const;
        /** @brief @p target 에 모듈 @p moduleName 의 자식 범위를 매달고 @p listAutoRegister 를 세웁니다. 실패하면 오류를 남기고 걷은 뒤 false 입니다. */
        [[nodiscard]] bool mountInto( SubsystemCollection& target, string_view moduleName, const vector<const ModuleSubsystemAutoRegister*>& listAutoRegister ) const;
        /**
         * @brief @p type 창구의 모듈이 보는 칸에서 @p typeHash 를 찾습니다 — 매단 자식이 공개한 칸(프로세스 범위의 자식이 먼저), 호스트 모듈이면 이어서
         *        엔진 범위부터 상위로 호스트 모듈에 보인다고 선언한 서브시스템. 없으면 nullptr 입니다.
         */
        void* findForModule( uint64 typeHash, ModuleLocatorType type ) const;
        /**
         * @brief 등록자를 올린 모듈 이미지마다의 빌드 열쇠(`ModuleBuildID::_id`)입니다. 새 주소만 OS 에 묻고, 떨어진 등록자의 주소는 캐시에서 버립니다.
         * @details 모듈이 오르내릴 때마다 모든 이미지를 다시 물으면 비용이 모듈 수의 제곱이다. 내린 이미지의 주소는 다른 이미지가 다시 쓸 수 있어 남기지 않는다.
         */
        vector<string> collectImageKeys();

    private:
        SubsystemCollection*                                     _pProcessScope;                                                 ///< 프로세스 범위(엔진보다 오래 산다)
        SubsystemCollection*                                     _pEngineScope;                                                  ///< 엔진 범위(엔진 기동 단계)
        SubsystemCollection*                                     _pGameInstanceScope;                                            ///< 지금 게임 인스턴스의 범위(`mountGameInstance`, 없으면 nullptr)
        vector<GameInstanceModule>                               _listGameInstanceModule;                                        ///< 올라온 모듈이 게임 인스턴스 범위로 등록한 줄(올라온 순서)
        SubsystemHostMask                                        _hostMask;                                                      ///< 자식 서브시스템을 세울 호스트 종류
        MulticastDelegate<void( string_view )>                   _arrPhaseSubscriber[static_cast<uint32>( ModulePhase::Count )]; ///< 단계마다의 구독자(`subscribeModulePhase`)
        unordered_map<string, HeadRecord>                        _mapHead;                                                       ///< 모듈 이름 → 마지막으로 걷은 등록자 머리
        unordered_map<string, vector<ModuleObjectAutoRegister*>> _mapAttachedObject;                                             ///< 모듈 이름 → 붙인 모듈 객체 등록자
        unordered_map<const void*, string>                       _mapImageKey;                                                   ///< 등록자 주소 → 그 이미지의 빌드 열쇠(`collectImageKeys`)
        MountedLocator                                           _mountedLocator;                                                ///< 게임 모듈 범위의 부모(매단 자식이 공개한 칸)
        MountedLocator                                           _hostModuleLocator;                                             ///< 에디터 모듈 범위의 부모(공개한 칸 + 호스트 모듈에 보이는 서브시스템)

        // GameFramework(어빌리티 · 온라인 서버)도 단계 알림을 구독해 칸을 `GameVisible` 로 건다(등록 줄은 .cpp).
        SW_SUBSYSTEM_SLOT( ModuleRegistrationHostSubsystem, Required, GameVisible );
    };
} // namespace sw
