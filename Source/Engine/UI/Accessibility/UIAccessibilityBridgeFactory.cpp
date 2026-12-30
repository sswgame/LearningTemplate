#include "pch.h"

#include "Core/Registry/RegistrationChain.h"

#include "Engine/UI/Accessibility/IUIAccessibilityBridge.h"

namespace sw
{
    namespace
    {
        struct UIAccessibilityBridgeFactoryInternal
        {
            /** @brief 플랫폼 브리지 등록자 사슬입니다(상수 초기화 — 정적 초기화 순서와 무관하다). */
            static SW_DEFINE_REGISTRY( getAutoRegisterChain, RegistrationChain<UIAccessibilityBridgeAutoRegister> )
        };
    } // namespace

    UIAccessibilityBridgeAutoRegister::UIAccessibilityBridgeAutoRegister( const utf8* pName, CreateFunction pCreate )
        : _pName{ pName }
        , _pCreate{ pCreate }
        , _pNext{ UIAccessibilityBridgeFactoryInternal::getAutoRegisterChain().pushFront( this ) }
    {
    }

    unique_ptr<IUIAccessibilityBridge> UIAccessibilityBridgeFactory::createForWindow( UISubsystem& ui, GenericWindow& window )
    {
        // 등록된 브리지가 없는 구성(AT-SPI 를 짓지 않은 리눅스 · 전용 서버)은 스크린 리더 연결이 없다 — 계약상의 nullptr 이다.
        const UIAccessibilityBridgeAutoRegister* pAutoRegister = UIAccessibilityBridgeFactoryInternal::getAutoRegisterChain().findSingle( "UI accessibility bridges" );
        if ( pAutoRegister == nullptr )
            return nullptr;
        return pAutoRegister->_pCreate( ui, window );
    }
} // namespace sw
