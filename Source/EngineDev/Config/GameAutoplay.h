/**
 * @file EngineDev/Config/GameAutoplay.h
 * @brief 게임의 자동 플레이(입력 없이 AI 가 조종 — 확인 · 녹화 · 벤치) 개발 스위치입니다. 게임이 자기 `Dev/` 에서 한 줄로 등록하고, 에디터 툴바 · 콘솔 · 명령줄이 같은 스위치를 켭니다.
 * @details 등록 틀만 여기 있다. 게임 `Dev/` 가 쓰고 배포는 짓지 않으므로 EngineDev 다(게임 모듈은 개발 구성에서만 EngineDev 를 링크한다). 켜는 장치(콘솔 `autoplay` · 런타임 칸 `IGameAutoplayQuery` 를 채우는 서브시스템)는 개발 도구 `DevTools/Diagnostics/GameAutoplaySubsystem.cpp` 다 — 게임 모드는 이 헤더를 모르고 칸만 읽는다.
 */
#pragma once
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Registry/NamedEntryRegistry.h"

#include "EngineDev/EngineDevAPI.h"

namespace sw
{
    /**
     * @brief 게임 하나의 자동 플레이 등록 줄입니다. 문자열 · 값은 등록한 이미지(게임 모듈)의 정적 저장소에 있습니다.
     * @details 켜짐 상태는 그 게임의 전역 변수(`-gv_<게임>AutoPlay`) 하나에 있습니다 — 명령줄 · 전역 변수 패널 · 콘솔 · 툴바가 모두 같은 값을
     *          바꾸므로 어긋날 자리가 없습니다.
     */
    struct GameAutoplayRegistration
    {
        const utf8* _pGameName;     ///< 게임 이름(툴팁)
        const utf8* _pDescription;  ///< 무엇을 자동으로 하는가(툴팁)
        const utf8* _pVariableName; ///< 켜짐을 든 전역 변수 이름(`gv_playgroundAutoPlay`)
        int32*      _pValue;        ///< 그 전역 변수(0 = 꺼짐)

        static constexpr const utf8* kEntryKind = "Game autoplay";

        const utf8* getEntryName() const { return _pVariableName; }
        bool        isEntryValid() const { return _pValue != nullptr; }
        /**
         * @brief 등록 목록입니다(등록 순서 · 이름은 전역 변수 이름). EngineDev 이미지의 함수 정적이라 게임 모듈이 바뀌어도 남는다.
         *        핫 리로드가 올리는 교체 이미지의 같은 이름은 대체한다(`RegistrationReloadScope`). 게임 스레드에서만 만진다.
         */
        SW_ENGINE_DEV_API static RegistrationList<const GameAutoplayRegistration>& getEntries();
    };
} // namespace sw

namespace sw
{
    /**
     * @class GameAutoplay
     * @brief 지금 올라온 게임의 자동 플레이 스위치입니다. 게임 코드는 이것을 부르지 않고 런타임 칸 `IGameAutoplayQuery` 를 읽습니다.
     * @details 등록은 게임 `Dev/` .cpp 의 `SW_GAME_AUTOPLAY` 한 줄이고, 모듈을 내리면(핫 리로드) 등록도 빠집니다. 레지스트리는 EngineDev 에 있습니다. 둘 이상이
     *          등록돼 있으면 마지막 것을 씁니다(테스트 게임은 한 번에 하나다). 이름(전역 변수 이름)이 같은 다른 등록은 거절하고, 핫 리로드가 올리는
     *          교체 이미지는 그 이름을 대체합니다(`RegistrationReloadScope` — 옛 이미지가 내려가도 새 등록이 남습니다). 게임 스레드에서만 씁니다.
     */
    class GameAutoplay : public NamedEntryRegistry<GameAutoplayRegistration>
    {
    public:
        /** @brief 지금 쓰는 등록입니다. 자동 플레이가 없는 게임이면 nullptr 입니다. */
        SW_ENGINE_DEV_API static const GameAutoplayRegistration* findActive();
        /** @brief 자동 플레이가 켜져 있으면 true 입니다(등록이 없으면 false). */
        SW_ENGINE_DEV_API static bool isOn();
        /**
         * @brief 켜거나 끕니다. 전역 변수 표를 거쳐 값을 써 변경 콜백 · 패널이 같이 따릅니다(표가 없으면 값에 바로 씁니다).
         * @return 등록이 없으면 false
         */
        SW_ENGINE_DEV_API static bool setOn( bool bOn );
    };

    /** @brief `SW_GAME_AUTOPLAY` 가 두는 정적 등록자입니다(거절된 등록은 내리지 않는다). */
    SW_DEFINE_NAMED_ENTRY_REGISTRAR( GameAutoplayRegistrar, GameAutoplayRegistration );
} // namespace sw

/**
 * @brief 게임의 자동 플레이를 그 전역 변수 바로 아래에서 등록합니다(게임 `Dev/` 의 `SW_TEST_GLOBAL_VARIABLE( int32, gv_x, 0, … )` 다음 줄).
 * @param gvName       켜짐을 든 int32 전역 변수
 * @param pGameName    게임 이름(리터럴)
 * @param pDescription 무엇을 자동으로 하는가(리터럴)
 */
#define SW_GAME_AUTOPLAY( gvName, pGameName, pDescription ) SW_STATIC_REGISTRATION( gameAutoplay, ::sw::GameAutoplayRegistration, ::sw::GameAutoplayRegistrar, gvName, pGameName, pDescription, #gvName, &gvName )
