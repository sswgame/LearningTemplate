/**
 * @file UIScreenSwitches.h
 * @brief 개발 스위치(전역 변수)를 따라 화면을 열고 닫는 등록입니다. 화면 .cpp 가 `SW_UI_SCREEN_SWITCH` 한 줄로 스스로 등록하고, `UISubsystem::update` 는 등록을 순서대로 돌기만 합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/UI/Screen/UIScreenDef.h"

namespace sw
{
    class UISubsystem;

    /**
     * @brief 스위치 함수입니다. 이 스위치가 전에 연 화면 @p current(없으면 무효)를 받아 스위치 값에 맞게 열고 닫은 뒤, 지금 열려 있는 화면(없으면 무효)을 돌려줍니다.
     * @details 같으면 아무것도 하지 않고 @p current 를 돌려준다. 게임 스레드의 `UISubsystem::update` 가 프레임마다 부른다.
     */
    using UIScreenSwitchFunction = UIScreenHandle ( * )( UISubsystem& uiSystem, UIScreenHandle current );

    /** @struct UIScreenSwitchRegistration @brief 등록 항목 하나입니다. 문자열과 함수는 등록한 이미지의 정적 저장소에 있습니다. */
    struct UIScreenSwitchRegistration
    {
        static constexpr const utf8* kEntryKind = "UI screen switch";

        const utf8*            _pName; ///< 스위치 이름(예: `UIDemo`). `UISubsystem` 이 연 화면을 이 이름으로 기억합니다.
        int32                  _order; ///< 도는 순서(작을수록 먼저). 같은 레이어의 화면은 먼저 연 것이 아래에 쌓입니다.
        UIScreenSwitchFunction _pFunction;

        const utf8* getEntryName() const { return _pName; }
        int32       getEntryOrder() const { return _order; }
        bool        isEntryValid() const { return _pFunction != nullptr; }
        /** @brief 등록 목록입니다((순서, 이름) 순 · 이름은 대소문자를 가린다). Engine 이미지의 함수 정적이라 게임 모듈이 바뀌어도 남는다. */
        SW_API static RegistrationList<const UIScreenSwitchRegistration>& getEntries();
    };
} // namespace sw

namespace sw
{
    /**
     * @class UIScreenSwitches
     * @brief 화면 스위치 레지스트리입니다. 같은 이름이 둘이면 뒤의 것을 거절하고 오류를 남깁니다.
     * @details 목록은 (순서, 이름) 순이라 정적 초기화 순서가 번역 단위마다 달라도 도는 순서가 같다. 게임 스레드와 정적 초기화에서만 쓴다.
     */
    class UIScreenSwitches : public NamedEntryRegistry<UIScreenSwitchRegistration>
    {
    public:
        /** @brief 등록 수입니다. */
        static uint32 getCount() { return UIScreenSwitchRegistration::getEntries().getCount(); }
        /** @brief 도는 순서로 @p index 번째 등록입니다. */
        static const UIScreenSwitchRegistration* getAt( uint32 index ) { return UIScreenSwitchRegistration::getEntries().getAt( index ); }

        /**
         * @brief 켜고 끄는 스위치 하나를 따르는 스위치 함수의 몸통입니다. @p bWanted 와 화면 상태가 다르면 @p current 를 닫거나 @p pOpen 으로 열고, 열면 입력을 탐색(Navigation)으로 둡니다.
         * @details @p bWanted 가 참인데 무효 핸들이 돌아오면 열기가 실패한 것이다. 부른 쪽이 스위치를 내려 프레임마다 다시 시도하지 않게 한다
         *          (스위치는 Shipping 에서 상수라 여기서 받아 고치지 않는다).
         */
        SW_API static UIScreenHandle syncBoolSwitch( UISubsystem& uiSystem, UIScreenHandle current, bool bWanted, UIScreenHandle ( *pOpen )( UISubsystem& uiSystem ) );
    };

    /** @brief `SW_UI_SCREEN_SWITCH` 가 두는 정적 등록자입니다(거절된 등록은 내리지 않는다). */
    SW_DEFINE_NAMED_ENTRY_REGISTRAR( UIScreenSwitchRegistrar, UIScreenSwitchRegistration );
} // namespace sw

/**
 * @brief 화면 스위치를 등록합니다(.cpp 의 파일 범위, `namespace sw` 안). @p id 는 정적 이름을 만드는 식별자입니다.
 * @details Shipping 은 Engine 을 통째로 링크하므로(`sw_link_whole_archive_internal`) 등록자가 링크에서 빠지지 않는다.
 */
#define SW_UI_SCREEN_SWITCH( id, pName, order, pFunction ) SW_STATIC_REGISTRATION( uiScreenSwitch, ::sw::UIScreenSwitchRegistration, ::sw::UIScreenSwitchRegistrar, id, pName, order, pFunction )
