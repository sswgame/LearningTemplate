/**
 * @file SceneSubsystemRegistry.h
 * @brief 씬 서브시스템(`ISceneSubsystem.h`)의 등록 줄 · 레지스트리 · 등록 매크로(`SW_SCENE_SUBSYSTEM`)입니다. 서브시스템 클래스의 .cpp 와 서브시스템을 만드는 매니저만 포함합니다.
 * @details 계약(`ISceneSubsystem`)을 보는 TU 는 서브시스템을 부르기만 하고, 등록 표의 의존(등록 목록 틀 · 씬 범위 · 프레임 단계 · 접근 선언)은 등록하는 .cpp 만 읽는다
 *          (헤더 팬인 다이어트 — 점수로 정했다. 언리얼도 `USubsystem` 계약과 수집기 `FSubsystemCollection` 을 다른 헤더에 둔다). 서브시스템 헤더는 `getSceneSubsystemRegistration` 을
 *          앞 선언(`SceneSubsystemRegistration`)으로만 든다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Subsystem/SubsystemSimulationRestoreContext.h"

#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Object/GameObject/Tick/SceneFrameAccess.h"
#include "Engine/World/Object/GameObject/Tick/SceneFrameStep.h"

namespace sw
{
    /** @brief 매니저 하나에 붙을 서브시스템을 만들어 씬 범위 @p scope 에 그 타입으로 넣습니다. */
    using CreateSceneSubsystemFunction = ISceneSubsystem& ( * )( GameObjectManager& manager, SubsystemCollection& scope );

    /** @struct SceneSubsystemRegistration @brief 등록 줄 하나입니다. 등록한 .cpp 의 정적 저장소에 있고, 그 주소가 서브시스템을 찾는 키입니다. */
    struct SceneSubsystemRegistration
    {
        static constexpr const utf8* kEntryType = "Scene subsystem";

        /**
         * @brief 서브시스템을 만들어 씬 범위에 넣는 함수입니다. 서브시스템 타입이 완전한 자리(그 서브시스템의 .cpp)에서 실체화합니다. `TService( GameObjectManager& )` 생성자가 있어야 합니다.
         * @details 범위는 넣은 타입으로 찾고 그 타입으로 지운다(정렬 할당 타입도 된다).
         */
        template <typename TService>
        static ISceneSubsystem& createSubsystem( GameObjectManager& manager, SubsystemCollection& scope )
        {
            return scope.emplaceSubsystem<TService>( manager ); // 만드는 동안 그 형식의 `kSubsystemMemoryTag` 가 걸린다
        }

        const utf8*                  _pName{};        ///< 서브시스템 형식 이름(한 형식을 두 번 올리면 두 자리와 함께 거절한다)
        CreateSceneSubsystemFunction _pCreate{};      ///< 서브시스템을 만드는 함수
        SceneFrameStep               _frameStep{};    ///< `update` 를 부를 프레임 단계
        SceneFrameAccess             _updateAccess;   ///< `update`(게임 스레드)가 읽고 쓰는 씬 데이터 — 다른 서브시스템의 넘긴 일과 겹치는지 매니저가 본다
        optional<SceneFrameStep>     _completeStep{}; ///< `update` 가 넘긴 워커 일을 마치는(`completeFrameJob`) 단계 — 그 단계 본문 앞. `_frameStep` 이하면 다음 프레임의 그 단계, 비면 넘기는 일이 없다
        SceneFrameAccess             _jobAccess{};    ///< 넘긴 일이 `_frameStep` 끝 ~ `_completeStep` 앞 사이에 읽고 쓰는 씬 데이터(일이 없거나 다음 프레임에 마치면 빈 선언)

        /** @brief 워커에 넘기는 프레임 일이 있으면 true 입니다. */
        bool hasFrameJob() const { return _completeStep.has_value(); }

        const utf8* getEntryName() const { return _pName; }
        bool        isEntryValid() const { return _pCreate != nullptr; }
        /** @brief 등록 목록입니다(올린 순서). Engine 이미지의 함수 정적입니다. */
        SW_API static RegistrationList<const SceneSubsystemRegistration>& getEntries();
    };

    /**
     * @class SceneSubsystemRegistry
     * @brief 씬 서브시스템의 레지스트리입니다. 정적 초기화에서 채우고 `GameObjectManager` 생성자가 읽습니다.
     */
    class SceneSubsystemRegistry : public NamedEntryRegistry<SceneSubsystemRegistration>
    {
    public:
        /** @brief 지금까지 올라온 등록 줄입니다(올린 순서). */
        static const vector<const SceneSubsystemRegistration*>& getAll() { return SceneSubsystemRegistration::getEntries().getItems(); }
    };

    /** @brief `SW_SCENE_SUBSYSTEM` 가 두는 정적 등록자입니다(모듈이 내려가면 뺀다). */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( SceneSubsystemAutoRegister, SceneSubsystemRegistration );

    /** @brief 형식 @p T 가 `kSimulationState` 를 선언했고 그 선언이 멤버(`writeSimulationState` · `restoreSimulationState`)와 맞으면 true 입니다(`SW_SCENE_SUBSYSTEM` 이 거는 검사). */
    template <typename T, typename = void>
    inline constexpr bool kSceneSubsystemSimulationStateMatches = false;
    template <typename T>
    inline constexpr bool kSceneSubsystemSimulationStateMatches<T, std::enable_if_t<kSubsystemSimulationStateDeclared<T>>> = T::kSimulationState.template matches<T>();
} // namespace sw

/**
 * @brief 서브시스템 @p Type 을 씬 서브시스템으로 등록하고 `Type::getSceneSubsystemRegistration()` 을 정의합니다(서브시스템의 .cpp, 파일 범위, `namespace sw` 안).
 *        @p frameStep 은 `update` 를 부를 `SceneFrameStep` 의 값 이름, @p updateAccess 는 `update` 가 읽고 쓰는 씬 데이터입니다(필수 — 없으면 전처리 오류).
 *        접근은 `SceneFrameAccess{}`(씬 데이터를 건드리지 않음) 또는 `SceneFrameAccess::make( 쓰기, 읽기, 지난 값 읽기 )` 로 적습니다(괄호 밖 쉼표는 인자를 가른다).
 *        리플레이 키에 상태를 싣는지는 형식 상수 `static constexpr SubsystemSimulationState kSimulationState`(`carried( 판 )` · `derived()` · `presentation()`)로 선언한다. 엔진 · 모듈 ·
 *        게임 인스턴스 서브시스템과 같은 꼴이다. 빠뜨리면 컴파일 오류이고, `carried` 이면 형식이 `writeSimulationState` · `restoreSimulationState` 를 public 멤버로 두어야 하며 아니면 두지 않아야 한다(컴파일 오류). 기반 가상 함수가 아니라 컬렉션이 넣을 때 함수 포인터로 찍는다(`SubsystemSimulationState::linkTo`).
 */
#define SW_SCENE_SUBSYSTEM( Type, frameStep, updateAccess ) SW_SCENE_SUBSYSTEM_REGISTRATION( Type, frameStep, updateAccess, ::sw::nullopt, ::sw::SceneFrameAccess{} )

/**
 * @brief `SW_SCENE_SUBSYSTEM` 와 같되 `update` 가 워커에 일을 넘기고 @p completeStep 단계 본문 앞에서 `completeFrameJob` 으로 마칩니다(파일 머리말의 "프레임 일").
 *        @p jobAccess 는 그 일이 사이에 읽고 쓰는 씬 데이터입니다.
 */
#define SW_SCENE_SUBSYSTEM_WITH_FRAME_JOB( Type, frameStep, updateAccess, completeStep, jobAccess ) SW_SCENE_SUBSYSTEM_REGISTRATION( Type, frameStep, updateAccess, ::sw::SceneFrameStep::completeStep, jobAccess )

/** @brief 위 두 매크로의 몸통입니다. @p completeStep 은 마치는 단계의 값(넘기는 일이 없으면 `nullopt`)이다. 직접 쓰지 않는다. */
#define SW_SCENE_SUBSYSTEM_REGISTRATION( Type, frameStep, updateAccess, completeStep, jobAccess )                                                                                                                                   \
    static_assert( ::sw::kSceneSubsystemSimulationStateMatches<Type>,                                                                                                                                                               \
                   #Type ": declare kSimulationState; carried needs the writeSimulationState/restoreSimulationState members, derived and presentation need none" );                                                                 \
    SW_STATIC_REGISTRATION( sceneService, ::sw::SceneSubsystemRegistration, ::sw::SceneSubsystemAutoRegister, Type, #Type, &::sw::SceneSubsystemRegistration::createSubsystem<Type>, ::sw::SceneFrameStep::frameStep, updateAccess, \
                            completeStep, jobAccess );                                                                                                                                                                              \
    const ::sw::SceneSubsystemRegistration& Type::getSceneSubsystemRegistration()                                                                                                                                                   \
    {                                                                                                                                                                                                                               \
        return sw_sceneService_##Type;                                                                                                                                                                                              \
    }
