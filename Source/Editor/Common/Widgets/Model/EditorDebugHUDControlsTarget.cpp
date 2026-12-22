// EditorDebugHUDControls 의 Model 반쪽(ImGui 없음): HUD 서브시스템을 에디터 · 호스트 범위에서 찾아 값을 모으고 명령을 넘긴다. 그리기는 `EditorDebugHUDControls.cpp`(View)다.
#include "pch.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/Client/DebugHUD/DebugHUDSubsystem.h"

#include "Editor/Common/Widgets/EditorDebugHUDControls.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

namespace sw::editor
{
    void EditorDebugHUDControls::gather( EditorDebugHUDControlsState& outState )
    {
        outState._listSection.clear();
        outState._listCornerName.clear();
        gatherToggle( outState );
        if ( outState._bAvailable == false )
            return;
        outState._corner     = static_cast<int32>( DebugHUDSubsystem::getCorner() );
        outState._opacity    = DebugHUDSubsystem::getOpacity();
        outState._minOpacity = DebugHUDSubsystem::kMinOpacity;
        outState._maxOpacity = DebugHUDSubsystem::kMaxOpacity;
        for ( int32 corner = 0; corner < static_cast<int32>( UICorner::Count ); ++corner )
        {
            outState._listCornerName.push_back( DebugHUDSubsystem::getCornerName( static_cast<UICorner>( corner ) ) );
        }
        const DebugHUDRegistrySubsystem* pRegistry = editor::findSubsystem<DebugHUDRegistrySubsystem>();
        if ( pRegistry == nullptr )
            return;
        for ( const DebugHUDSectionRegistration* pSection : pRegistry->getSections() )
        {
            // 실행이 켜는 섹션은 `setSectionShown` 이 거절한다 — 체크 상자로 그리면 누를 때마다 "등록이 풀렸다" 경고만 남는다.
            if ( pSection->isUserSection() )
                outState._listSection.push_back( EditorDebugHUDSectionRow{ pSection->_pName, pSection->_pTitle, DebugHUDSubsystem::isSectionShown( *pSection ) } );
        }
    }

    void EditorDebugHUDControls::gatherToggle( EditorDebugHUDControlsState& outState )
    {
        const DebugHUDSubsystem* pHUD = editor::findSubsystem<DebugHUDSubsystem>();
        outState._bAvailable          = pHUD != nullptr;
        outState._bShown              = pHUD != nullptr && pHUD->isShown();
    }

    void EditorDebugHUDControls::setShown( bool bShown )
    {
        DebugHUDSubsystem* pHUD = editor::findSubsystem<DebugHUDSubsystem>();
        if ( pHUD != nullptr )
            pHUD->setShown( bShown );
    }

    bool EditorDebugHUDControls::setSectionShown( const utf8* pName, bool bShown )
    {
        DebugHUDSubsystem* pHUD = editor::findSubsystem<DebugHUDSubsystem>();
        return pHUD != nullptr && pHUD->setSectionShown( pName, bShown );
    }

    void EditorDebugHUDControls::setCorner( int32 corner )
    {
        DebugHUDSubsystem* pHUD = editor::findSubsystem<DebugHUDSubsystem>();
        if ( pHUD != nullptr )
            pHUD->setCorner( static_cast<UICorner>( corner ) ); // 범위 밖 값은 `getCornerName` 이 모서리 표 안으로 접는다
    }

    void EditorDebugHUDControls::setOpacity( float32 opacity )
    {
        DebugHUDSubsystem* pHUD = editor::findSubsystem<DebugHUDSubsystem>();
        if ( pHUD != nullptr )
            pHUD->setOpacity( opacity );
    }

    bool EditorDebugHUDControls::openWindow()
    {
        DebugHUDSubsystem* pHUD = editor::findSubsystem<DebugHUDSubsystem>();
        return pHUD != nullptr && pHUD->openWindow();
    }
} // namespace sw::editor
