/**
 * @file EngineScopeUtil.h
 * @brief 엔진 범위의 창구(`EngineScopeUtil`)와 엔진의 호스트 종류 비트입니다. 어느 층 · 모듈에서 include 해도 되는 헤더다.
 * @details 서브시스템이 선언하는 `SubsystemHostMask` 의 뜻은 엔진이 정한다(Core 는 비트만 안다).
 *          언리얼 모듈의 호스트 종류(`Runtime` · `ServerOnly` · `ClientOnly`)와 서브시스템의 `ShouldCreateSubsystem` 처럼, 서브시스템이 자기가 올라갈 호스트를
 *          말하고 목록(`SubsystemCollection::initializeAll`)이 호스트 종류로 거른다. 어디서나 도는 것은 `SubsystemHostMask::All` 이다.
 *          서브시스템 찾기(`EngineScopeUtil::getSubsystem<T>()`, 본문은 `EngineSubsystems.h`)는 엔진 · 앱 · 테스트 전용이고, 모듈은 자기 범위의 창구
 *          (`GameInstanceSubsystem::findSubsystem<T>()` · `editor::EditorSubsystem::findSubsystem<T>()`)를 쓴다. 그 창구가 호스트 범위를 받지 못한 실행(쿠커 · 테스트 하네스)에서 엔진 범위로 내려갈 때 `EngineScopeUtil::getEngineSubsystems` 만 본다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/vector.h"
#include "Core/Subsystem/Subsystem.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class ISubsystemLocator;
    class SubsystemCollection;

    namespace engine
    {
        class EngineRegistrationList; // 서브시스템을 얻기만 하는 TU 가 등록 목록 헤더(EngineSubsystemRegistration.h)를 읽지 않게 앞 선언한다

        /**
         * @brief 묶인 엔진 범위의 서브시스템을 찾고 게임 인스턴스의 경계를 알립니다. 묶고 끊는 것은 등록 목록(`EngineRegistrationList`)이 한다.
         * @details `getSubsystem` · `findSubsystem` 의 본문은 엔진 · 앱 · 테스트만 include 하는 `EngineSubsystems.h` 에 있다. 반환 형식이 추론이라 그 헤더를 읽지 않은 모듈이 부르면 컴파일 오류다.
         */
        struct SW_API EngineScopeUtil
        {
            /**
             * @brief 엔진 이미지의 등록 목록입니다 — 정적 등록자가 달고, 엔진이 단계의 공장을 돌리고 칸을 묶는다. 프로세스에 하나다(칸이 타입마다 프로세스에 하나라 목록도 하나다).
             * @note 쓰는 쪽은 `EngineSubsystemRegistration.h` 를 include 한다.
             */
            static EngineRegistrationList& getRegistrationList();
            /**
             * @brief 필수 칸(`SW_SUBSYSTEM_SLOT( T, Required, … )`)을 모두 찾았는지 반환합니다. 묶을 때 한 번 센 값입니다.
             * @details `Component::getTypeInfo()` 가 캐스트마다 이것을 부르므로 부를 때마다 칸을 훑지 않는다.
             */
            static bool isEveryEngineSubsystemBound();

            /**
             * @brief 엔진 서브시스템 @p T 입니다. 바인딩 뒤에는 늘 있다 — 비었으면 부른 쪽의 잘못이라 멈춥니다.
             * @details 필수 칸(`SW_SUBSYSTEM_SLOT( T, Required, … )`)만 됩니다. 비어 있을 수 있는 칸(`Optional`)과 칸이 없는 타입은 컴파일 오류이고 `findSubsystem<T>()` 를 씁니다.
             *          칸 선언은 타입 헤더에 있으므로 그 헤더를 include 해야 한다(앞으로 선언만으로는 칸이 보이지 않는다).
             */
            template <class T>
            static auto& getSubsystem();
            /**
             * @brief 엔진 서브시스템 @p T 입니다. 없으면 nullptr 이므로 받는 쪽이 확인해야 합니다(바인딩 전 · 선택 칸. 필수 칸은 엔진이 서기 전에 모두 채워지므로 `getSubsystem` 을 쓴다).
             * @details 칸이 있는 타입은 그 칸을 읽고, 칸이 없는 타입은 바인딩한 범위에서 상위로 올라가며 찾는다(선형 검색 — 핫 패스면 칸을 선언한다).
             *          `const T` 로 찾으면 const 로 건 객체(전용 서버의 `const ServerConfig`)도 찾고 const 포인터를 돌려준다(`findInLocator` 와 같은 규칙).
             */
            template <class T>
            static auto* findSubsystem();

            /** @brief 바인딩한 엔진 범위의 로케이터입니다(씬 범위의 부모로도 넘긴다). 바인딩 전이면 nullptr 입니다. */
            static const ISubsystemLocator* getEngineSubsystems();

            /**
             * @brief 게임 인스턴스의 수명 경계를 엔진 · 모듈 서브시스템에 알립니다(`Subsystem::resetGameInstanceState`). 게임 스레드에서 부릅니다.
             * @details 게임 다시 시작(`GameHostLoop::restartGame`) · 타이틀 복귀(`GameSceneSubsystem`) · PIE 시작과 멈춤이 모두 이 함수 하나를 부른다. 자동화 단계는 게임 다시 시작이다.
             *          모듈 핫 리로드 · 장치 교체는 월드와 연결을 잇는 인스턴스 재생성이라 경계가 아니다(부르지 않는다). 엔진이 묶이지 않았으면 할 일이 없다.
             */
            static void notifyGameInstanceBoundary( GameInstanceBoundary boundary );

            /** @brief OS 의 메모리 부족 통지를 엔진 · 모듈 서브시스템에 알립니다(`Subsystem::trimMemory`). 게임 스레드에서 부릅니다. 엔진이 묶이지 않았으면 할 일이 없다. */
            static void notifyMemoryPressure( MemoryPressureLevel level );

            /** @brief 묶인 범위(모듈이 매단 자식 · 상위 범위까지)의 초기화된 서브시스템을 낮은 범위(먼저 서는 쪽)부터 채웁니다. 엔진이 묶이지 않았으면 비운다. */
            static void collectInitializedSubsystems( vector<Subsystem*>& outListSubsystem );
        };

    } // namespace engine

    /** @brief 엔진 호스트 종류의 비트입니다. 종류를 늘리면 비트 하나를 더하고, 그 호스트에서 돌 서브시스템 선언만 고친다. */
    struct EngineSubsystemHost
    {
        /** @brief 창 · 렌더러 · 플레이어 설정이 있는 호스트(App · 에디터)입니다. */
        static constexpr SubsystemHostMask kClient = static_cast<SubsystemHostMask>( 1 << 0 );
        /** @brief 전용 서버(Server 실행 파일)입니다. */
        static constexpr SubsystemHostMask kServer = static_cast<SubsystemHostMask>( 1 << 1 );
        /**
         * @brief 테스트 하네스입니다. 창 · GPU · 플레이어 설정 · 글꼴 · UI · 텔레메트리를 세우지 않는다(클라이언트 전용인 것은 서비스 표의 자리로만 있다).
         * @details 어디서나 도는 것(`SubsystemHostMask::All`)만 이 호스트에서 돈다 — 하네스가 클라이언트 전용 서브시스템을 넣어도 서지 않는다.
         */
        static constexpr SubsystemHostMask kTestHarness = static_cast<SubsystemHostMask>( 1 << 2 );
    };

    /**
     * @brief 호스트가 에디터를 띄우는지입니다(`-EnableEditor`). 명령줄을 읽는 호스트(App)가 한 번 정하고 개발 계층 · 게임 호스트 루프 · 개발 콘솔이 그대로 받는다.
     * @details 전용 서버는 늘 Runtime 이다. 유니티의 Runtime · Editor 구분, 언리얼 `GIsEditor` 자리다. 엔진 서비스는 이 값을 인자로 받지 않는다 — 호스트가 값을 보고 어느 연결을 부를지 정한다(`UIPlatformBinding::installGameWindow`).
     */
    ENUM()
    enum class HostType : uint8
    {
        Runtime, ///< 에디터 없이 게임 · 서버만 돈다
        Editor,  ///< 에디터 인스턴스를 든다(`EditorHostModule`)
    };
} // namespace sw
