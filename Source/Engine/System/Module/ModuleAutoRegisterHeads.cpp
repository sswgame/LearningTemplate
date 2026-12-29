#include "pch.h"

#include "Engine/System/Module/ModuleAutoRegisterHeads.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/ModuleObjectAutoRegister.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"
#include "Engine/Base/Subsystem/EngineSubsystemHost.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/System/Config/EngineDefaultSettings.h"
#include "Engine/System/Subsystem/CrashHandlerSubsystem.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/DescAutoRegister.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 모듈마다의 등록 상태를 가진 서브시스템입니다(엔진 서비스 범위). 모듈 등록 · 해제는 엔진 서비스가 선 동안에만 일어난다(아래가 서비스를 부른다).
         * @details 없으면 엔진을 세우지 않은 실행의 잘못이라 모든 구성에서 멈춘다 — 예전에는 소유자 없는 엔진 수명 맵 둘이 이 상태를 들었다.
         */
        ModuleRegistrationHostSubsystem& getRegistrationHost()
        {
            return engine::EngineScopeUtil::getSubsystem<ModuleRegistrationHostSubsystem>();
        }

        /** @brief 모듈 단계 알림을 보내는 유일한 자리입니다(`ModuleRegistrationHostSubsystem::PhasePublishKey` 를 여기서만 낸다). */
        struct ModulePhasePublisher : private PassKeyAccess<ModuleRegistrationHostSubsystem::PhasePublishKey>
        {
            static void publish( ModulePhase phase, string_view moduleName ) { getRegistrationHost().publishModulePhase( makeKey(), phase, moduleName ); }
        };

        /** @brief 내리는 모듈의 컴포넌트를 그 자리에서 해체합니다(`ObjectDestructionKey` 를 여기서만 낸다). */
        struct ModuleComponentDestruction : private PassKeyAccess<ObjectDestructionKey>
        {
            static void run( GameObjectManager& manager, string_view moduleName ) { manager.destroyComponentsOfModule( moduleName, makeKey() ); }
        };

        /** @brief 모듈 이미지가 오르거나 내린 뒤 빌드 id 를 다시 적게 합니다. 크래시 처리기는 코어 범위라 바로 부르고, 기동 단계의 받는 쪽은 구독한다. */
        void publishImagesChanged( string_view moduleName )
        {
            CrashHandlerSubsystem* const pCrashHandler = engine::EngineScopeUtil::findSubsystem<CrashHandlerSubsystem>();
            if ( pCrashHandler != nullptr )
                pCrashHandler->refreshBuildID();
            ModulePhasePublisher::publish( ModulePhase::ImagesChanged, moduleName );
        }

        /** @brief 로드된 씬마다 오브젝트 매니저가 있으면 @p function( 매니저 ) 를 부릅니다. */
        template <typename TFunction>
        void forEachGameObjectManager( TFunction&& function )
        {
            vector<Scene*> listScene;
            engine::EngineScopeUtil::getSubsystem<SceneSubsystem>().collectAllScenes( listScene );
            for ( Scene* const pScene : listScene )
            {
                if ( pScene->getObjectManager() != nullptr )
                    function( *pScene->getObjectManager() );
            }
        }

        /** @brief @p pHead 의 등록자 가운데 @p stage 차례인 것을 만든 순서(정적 초기화 순서)로 붙이고 @p moduleName 아래 기록합니다. */
        void attachModuleObjects( string_view moduleName, ModuleObjectAutoRegister* pHead, ModuleObjectAutoRegister::AttachStage stage )
        {
            vector<ModuleObjectAutoRegister*> listAutoRegister;
            for ( ModuleObjectAutoRegister* pAutoRegister = pHead; pAutoRegister != nullptr; pAutoRegister = pAutoRegister->getNext() )
            {
                if ( pAutoRegister->getAttachStage() == stage )
                    listAutoRegister.push_back( pAutoRegister );
            }
            if ( listAutoRegister.empty() )
                return;
            vector<ModuleObjectAutoRegister*>& listAttached = getRegistrationHost().getAttachedObjects()[string{ moduleName }];
            for ( size_t index = listAutoRegister.size(); index > 0; --index )
            {
                listAutoRegister[index - 1]->attach( *engine::EngineScopeUtil::getEngineSubsystems() );
                listAttached.push_back( listAutoRegister[index - 1] );
            }
        }

        /** @brief @p moduleName 아래 붙인 등록자 가운데 @p stage 차례인 것을 떼는 차례(`getDetachPass`)대로, 같은 차례 안에서는 붙인 역순으로 뗍니다. */
        void detachModuleObjects( string_view moduleName, ModuleObjectAutoRegister::AttachStage stage )
        {
            unordered_map<string, vector<ModuleObjectAutoRegister*>>& mapAutoRegister = getRegistrationHost().getAttachedObjects();
            const auto                                                it              = ContainerUtil::find( mapAutoRegister, moduleName );
            if ( it == mapAutoRegister.end() )
                return;
            vector<ModuleObjectAutoRegister*> listAttached;
            vector<ModuleObjectAutoRegister*> listLeft;
            for ( ModuleObjectAutoRegister* const pAutoRegister : it->second )
            {
                ( pAutoRegister->getAttachStage() == stage ? listAttached : listLeft ).push_back( pAutoRegister );
            }
            if ( listLeft.empty() )
                mapAutoRegister.erase( it );
            else
                it->second = std::move( listLeft );
            if ( listAttached.empty() )
                return;
            uint32 lastPass{ 0 };
            for ( const ModuleObjectAutoRegister* pAutoRegister : listAttached )
            {
                lastPass = MathUtil::max( lastPass, pAutoRegister->getDetachPass() );
            }
            for ( uint32 pass = 0; pass <= lastPass; ++pass )
            {
                for ( size_t index = listAttached.size(); index > 0; --index )
                {
                    if ( listAttached[index - 1]->getDetachPass() == pass )
                        listAttached[index - 1]->detach( *engine::EngineScopeUtil::getEngineSubsystems() );
                }
                ModulePhasePublisher::publish( ModulePhase::ObjectsDetached, moduleName ); // 이 차례의 줄로 만든 인스턴스를 다음 차례 전에 거둔다
            }
        }

        /**
         * @brief enum 전역 변수의 글 값을 리플렉션 열거자로 읽습니다(`GlobalVariableEnumTextParser`).
         * @details 타입 이름은 정의 매크로의 `#enumType` 이라 인턴해도 된다. `findInterned` 로 찾으면 그 이름을 아직 아무도 인턴하지 않은
         *          기동 시점(App)에 빈 해시가 나와 모든 이름이 "없다" 가 된다 — 테스트 프로세스는 다른 테스트가 먼저 인턴해 두어 가려진다.
         */
        [[nodiscard]] bool parseGlobalVariableEnumText( string_view enumType, string_view text, int64& outValue )
        {
            // 숫자 글도 열거자인 값만 받는다(`tryParseText`). 8 바이트 enum 이 있어 자르지 않고 넘긴다 — 칸 크기는 전역 변수 쪽이 본다.
            const EnumInfo* pEnum = engine::EngineScopeUtil::getSubsystem<TypeRegistry>().findEnum( hashed_string( enumType.data(), static_cast<uint32>( enumType.size() ) ) );
            return pEnum != nullptr && pEnum->tryParseText( text, outValue );
        }
    } // namespace

    namespace engine
    {
        bool ModuleRegistrationUtil::verifyModuleAutoRegisterNames( string_view moduleName, const ModuleAutoRegisterHeads& heads )
        {
            bool bMatched = true;
            for ( const GlobalVariableAutoRegister* pAutoRegister = heads._pVariable; pAutoRegister != nullptr; pAutoRegister = pAutoRegister->_pNext )
            {
                if ( moduleName == pAutoRegister->_desc._moduleName )
                    continue;
                SW_LOG_ERROR_ID( "ModuleTypeRegistry.GlobalVariableBelongsModule", "Global variable %# belongs to module '%#' but was loaded with '%#' — load that module first (ModuleHotReloadManager::loadSharedModule)",
                                 pAutoRegister->_desc._name, pAutoRegister->_desc._moduleName, moduleName );
                bMatched = false;
            }
            return bMatched;
        }

        /** @brief 등록이 씬을 거드는가 — 씬 관리자가 선 뒤(모듈 로드 · 리로드)만 그렇다. */
        ENUM()
        enum class SceneSync : uint8
        {
            None,       ///< 엔진 기동의 호스트 라이브러리 등록 — 리플렉션이 씬 관리자보다 먼저 서므로(씬이 리플렉션에 기댄다) 아직 선 씬도 로드도 없다
            WithScenes, ///< 진행 중인 씬 로드를 기다리고 로드된 씬의 틱 표를 다시 짓게 한다
        };
        /** @brief 등록자를 차례로 올립니다. 기본 설정이나 모듈 서브시스템이 서지 못하면 그 뒤 단계를 하지 않고 false 다(실패는 각 단계가 로그로 남겼다). */
        [[nodiscard]] static bool registerTypesFromHeads( string_view moduleName, const ModuleAutoRegisterHeads& heads, SceneSync sceneSync );

        bool ModuleRegistrationUtil::registerHostLibraryTypes()
        {
            ModuleAutoRegisterHeads heads = ModuleRegistrationUtil::peekGlobalAutoRegisterHeads();
            // 기본 설정 등록자는 사슬에 남긴다. 엔진 기본 에셋을 읽은 뒤 `EngineDefaultAssetsSubsystem` 이 걷는다(리플렉션은 그보다 먼저 선다).
            ModuleAutoRegisterHeads leftHeads{};
            leftHeads._pDefaultSettings = heads._pDefaultSettings;
            heads._pDefaultSettings     = nullptr;
            ModuleRegistrationUtil::setGlobalAutoRegisterHeads( leftHeads );
            // 타입 머리 캐시 · 모듈 서브시스템 자리의 이름 — 호스트 라이브러리는 내리지 않는다. 씬 관리자는 아직 서지 않았다(초기화 의존 검사가 잡은 자리).
            return registerTypesFromHeads( "Engine", heads, SceneSync::None );
        }

        ModuleAutoRegisterHeads ModuleRegistrationUtil::peekGlobalAutoRegisterHeads()
        {
            ModuleAutoRegisterHeads heads;
            heads._pType            = TypeAutoRegister::getChain().getHead();
            heads._pEnum            = EnumAutoRegister::getChain().getHead();
            heads._pVariable        = GlobalVariableAutoRegister::getChain().getHead();
            heads._pObject          = ModuleObjectAutoRegister::getChain().getHead();
            heads._pSubsystem       = ModuleSubsystemAutoRegister::getChain().getHead();
            heads._pDefaultSettings = EngineDefaultSettingsAutoRegister::getChain().getHead();
            return heads;
        }

        void ModuleRegistrationUtil::setGlobalAutoRegisterHeads( const ModuleAutoRegisterHeads& heads )
        {
            TypeAutoRegister::getChain().resetHead( heads._pType );
            EnumAutoRegister::getChain().resetHead( heads._pEnum );
            GlobalVariableAutoRegister::getChain().resetHead( heads._pVariable );
            ModuleObjectAutoRegister::getChain().resetHead( heads._pObject );
            ModuleSubsystemAutoRegister::getChain().resetHead( heads._pSubsystem );
            EngineDefaultSettingsAutoRegister::getChain().resetHead( heads._pDefaultSettings );
        }

        bool ModuleRegistrationUtil::registerModuleTypes( string_view moduleName, const ModuleAutoRegisterHeads& heads )
        {
            if ( registerTypesFromHeads( moduleName, heads, SceneSync::WithScenes ) )
                return true;
            // 반쯤 오른 모듈은 남기지 않는다. 이미 올린 타입 · 변수 · 기본 설정 · 한 범위의 서브시스템을 걷어야 부르는 쪽이 모듈 로드를 되돌릴 수 있다.
            ModuleRegistrationUtil::unregisterModuleTypes( moduleName );
            return false;
        }

        static bool registerTypesFromHeads( string_view moduleName, const ModuleAutoRegisterHeads& heads, SceneSync sceneSync )
        {
            const ScopedMemoryTag memoryScope{ TypeRegistry::kSubsystemMemoryTag };
            // 모듈 이미지의 정적 등록 줄이 가장 먼저 붙는다. 타입 등록이 그 표(편집기 메타데이터)를 읽고, 서브시스템 초기화도 읽을 수 있다. 떼기는 타입을 걷은 뒤다.
            if ( heads._pObject != nullptr )
                attachModuleObjects( moduleName, heads._pObject, ModuleObjectAutoRegister::AttachStage::BeforeTypes );
            // 전역 변수는 새로 뗀 것만 올린다(아래 캐시에 넣지 않는다) — 각자 찍힌 모듈 이름으로. 모듈이 자기 변수를 읽기 전에 커맨드라인 보류값이 여기서 적용된다.
            if ( heads._pVariable != nullptr )
                EngineScopeUtil::getSubsystem<GlobalVariableManager>().registerPendingVariables( heads._pVariable );
            // 리로드로 같은 모듈이 다시 오면 머리가 비어 온다 — 캐시에 남은 것을 쓴다.
            const ModuleRegistrationHostSubsystem::HeadRecord merged    = getRegistrationHost().mergeHeads( moduleName, { heads._pType, heads._pEnum } );
            TypeAutoRegister* const                           pTypeHead = merged._pTypeHead;
            EnumAutoRegister* const                           pEnumHead = merged._pEnumHead;

            // 컴포넌트 생성 함수는 타입과 함께 오른다(`TypeInfo::_addComponent`) — 씬마다 팩토리 표를 다시 채울 일이 없다.
            // 등록은 바뀐 타입과 그 자손의 상속 캐시를 비우고 다시 짓는다 — 워커가 짓는 씬 로드가 그 캐시를 읽는 중이면 경합이다. 먼저 끝나기를 기다린다.
            if ( sceneSync == SceneSync::WithScenes )
                EngineScopeUtil::getSubsystem<SceneSubsystem>().waitForPendingLoad();
            {
                // 계측: 등록 시간 · `MemoryTag::Reflection` 살아 있는 바이트 차이 · 상속 캐시를 비운 타입 수. 추적이 꺼져 있으면 바이트는 0 이다.
                SW_PROFILE_SCOPE( "Reflection.registerModuleTypes" );
                TypeRegistry&         registry          = EngineScopeUtil::getSubsystem<TypeRegistry>();
                const MemoryProfiler* pProfiler         = EngineScopeUtil::findSubsystem<MemoryProfiler>();
                const uint64          bytesBefore       = pProfiler != nullptr ? pProfiler->getStats( MemoryTag::Reflection )._currentAllocatedBytes : 0;
                const uint64          invalidatesBefore = registry.getInheritedCacheInvalidations();
                const Stopwatch       watch;
                registry.registerPendingTypes( pTypeHead, pEnumHead );
                const uint64 bytesAfter = pProfiler != nullptr ? pProfiler->getStats( MemoryTag::Reflection )._currentAllocatedBytes : 0;
                SW_LOG_INFO_ID( "ModuleTypeRegistry.RegisterModuleTypes", "Registered reflection types of '%#' in %# us (+%# Reflection bytes, %# inherited-cache invalidations)", moduleName,
                                watch.getElapsed().toMicroseconds(), static_cast<int64>( bytesAfter ) - static_cast<int64>( bytesBefore ),
                                registry.getInheritedCacheInvalidations() - invalidatesBefore );
            }

            // 모듈의 엔진 기본 설정 표는 타입(읽기가 리플렉션을 쓴다) 뒤, 서브시스템 · 등록 줄 앞에 읽는다(그 초기화가 기본값을 읽을 수 있다). 새로 뗀 것만이다.
            // 엔진 기본 에셋이 없는 호스트에는 읽을 경로가 없다.
            EngineDefaultAssetsSubsystem* const pDefaultAssets = heads._pDefaultSettings != nullptr ? EngineScopeUtil::findSubsystem<EngineDefaultAssetsSubsystem>() : nullptr;
            if ( pDefaultAssets != nullptr && pDefaultAssets->loadDefaultSettings( moduleName, heads._pDefaultSettings ) == false )
                return false;

            // 모듈 서브시스템은 타입이 오른 뒤에 선다(초기화가 그 모듈의 리플렉션 타입을 쓸 수 있다). 새로 뗀 것만 — 리로드는 내릴 때 걷었다.
            if ( heads._pSubsystem != nullptr && getRegistrationHost().mountModule( moduleName, heads._pSubsystem ) == false )
                return false;

            // 엔진 밖 레지스트리(편집기 확장 · 키트)의 등록자도 새로 뗀 것만 붙인다. 모듈을 내리기 전에 같은 이름으로 뗀다. 모듈 서브시스템이 선 뒤다 — 그 레지스트리가 모듈 서브시스템일 수 있다(내릴 때는 떼고 나서 서브시스템을 내린다).
            if ( heads._pObject != nullptr )
                attachModuleObjects( moduleName, heads._pObject, ModuleObjectAutoRegister::AttachStage::AfterSubsystems );
            // 타입 · 서브시스템 · 등록 줄이 다 올랐다. 모듈 타입을 훑어 짓는 쪽(반사 개발 명령 · 감시 값 색인)이 이 모듈 몫을 더한다. 내릴 때의 `ModulePhase::Unloading` 과 짝이다.
            ModulePhasePublisher::publish( ModulePhase::TypesRegistered, moduleName );
            // 크래시 문맥 · 텔레메트리의 빌드 id 가 이 모듈 이미지까지 접어 리플레이 머리와 같은 값이 된다. 이 길은 Reflection 초기화 안에서도 돌아
            // 기동 단계의 받는 쪽을 찾으면 선언하지 않은 의존이라 알리기만 한다.
            publishImagesChanged( moduleName );

            if ( sceneSync == SceneSync::None )
                return true;
            // 다시 등록된 타입은 새 TypeInfo 지만 포인터를 든 쪽은 세대(`TypeLookupCache`)로 다시 찾는다 — 다시 묶을 것은 없고 틱 항목만 다시 짓게 한다.
            forEachGameObjectManager( []( GameObjectManager& manager )
            { manager.markTickStagesDirty(); } );
            return true;
        }

        bool ModuleRegistrationUtil::registerGlobalVariableEnumNames()
        {
            GlobalVariableManager& variables = EngineScopeUtil::getSubsystem<GlobalVariableManager>();
            variables.setEnumTextParser( SW_DELEGATE_FUNCTION( GlobalVariableEnumTextParser, parseGlobalVariableEnumText ) );
            return variables.applyPendingEnumText();
        }

        void ModuleRegistrationUtil::unregisterGlobalVariableEnumNames()
        {
            // 파서는 매니저의 멤버다 — 매니저가 이미 내려갔으면 뗄 것도 함께 사라졌다.
            GlobalVariableManager* const pVariables = EngineScopeUtil::findSubsystem<GlobalVariableManager>();
            if ( pVariables != nullptr )
                pVariables->setEnumTextParser( GlobalVariableEnumTextParser{} );
        }

        void ModuleRegistrationUtil::unregisterModuleTypes( string_view moduleName )
        {
            getRegistrationHost().removeHeads( moduleName );
            // 모듈 타입의 인스턴스를 든 쪽(UI 화면 · 어빌리티 · 편집기)이 타입의 모듈 이름으로 자기 것을 놓는다 — 타입과 코드가 아직 있을 때다.
            ModulePhasePublisher::publish( ModulePhase::Unloading, moduleName );
            // 그다음 모듈의 등록 줄을 뗀다 — 레지스트리가 그 줄로 만든 인스턴스(패널 · 명령 …)를 이 안에서 거둔다.
            detachModuleObjects( moduleName, ModuleObjectAutoRegister::AttachStage::AfterSubsystems );
            EngineScopeUtil::getSubsystem<SceneSubsystem>().waitForPendingLoad(); // 해제도 상속 캐시를 비운다(등록과 같은 이유)
            // 씬은 엔진이 소유해 모듈보다 오래 산다. 이 모듈 타입의 인스턴스가 남아 있으면 vtable 이 사라진 객체가 된다.
            // 타입(생성 함수 포함)을 걷기 전에 인스턴스부터 지운다(소멸자가 아직 있는 동안).
            // 미리보기 씬(열린 프리팹 · 캐릭터 창)도 같다 — 창은 자기 상태를 위 알림에서 맡아 두고 새 이미지로 되돌린다(`EditorPreviewPanel`).
            // 남의 모듈 타입 객체를 든 컴포넌트(어빌리티 · 세트)는 위 알림(`ModulePhase::Unloading`)에서 이미 놓았다. 이제 그 모듈 타입의 컴포넌트를 지운다.
            forEachGameObjectManager( [moduleName]( GameObjectManager& manager )
            { ModuleComponentDestruction::run( manager, moduleName ); } );
            // 모듈 서브시스템은 그것을 빌려 쓰는 인스턴스(컴포넌트 · 등록 줄)가 모두 놓은 뒤, 타입과 코드가 아직 있을 때 걷는다.
            getRegistrationHost().unmountModule( moduleName );
            // 기본 설정 값은 읽는 쪽(컴포넌트 · 서브시스템)이 모두 내려간 뒤, 소멸 코드가 든 이미지가 아직 있을 때 놓는다.
            EngineDefaultAssetsSubsystem* const pDefaultAssets = EngineScopeUtil::findSubsystem<EngineDefaultAssetsSubsystem>();
            if ( pDefaultAssets != nullptr )
                pDefaultAssets->releaseDefaultSettings( moduleName );
            EngineScopeUtil::getSubsystem<TypeRegistry>().unregisterTypesByModule( moduleName );
            EngineScopeUtil::getSubsystem<GlobalVariableManager>().unregisterVariablesByModule( moduleName );
            // 정적 등록 줄은 마지막에 뗀다 — 위에서 지운 컴포넌트 · 서브시스템의 소멸이 그 표를 읽을 수 있다. 옛 이미지는 언로드를 미뤄도 여기서 표를 비운다.
            detachModuleObjects( moduleName, ModuleObjectAutoRegister::AttachStage::BeforeTypes );
            publishImagesChanged( moduleName );
        }
    } // namespace engine
} // namespace sw

#include "ModuleAutoRegisterHeads.cpp.gen.inl"
