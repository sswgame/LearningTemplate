#include "pch.h"

#include "Dev/Engine/Automation/AutomationScratch.h"

#include "Core/File/PathText.h"

#include "Engine/Content/AssetPaths.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    void AutomationScratchFolder::validate( ValidationContext& context ) const
    {
        // 사본 도메인 이름은 표(`ContentFolders.json` `_domainRoles`)가 정한다. 시나리오가 적은 앞머리가 표와 다르면 다른 폴더를 쓰지 않고 여기서 거절한다.
        const string_view scratchDomain = AssetPaths::getDomainName( AssetDomainRole::Scratch );
        if ( _sourceID.empty() || _scratchID.empty() )
        {
            context.addError( "AutomationScratch.Invalid", "<Scratch> needs from=\"<asset id>\" and as=\"%#/<name>\"", scratchDomain );
            return;
        }
        const bool bLeavesTree = PathText::hasParentComponent( _sourceID ) || PathText::hasParentComponent( _scratchID );
        if ( bLeavesTree )
        {
            context.addError( "AutomationScratch.Invalid", "<Scratch> ids may not use '..'" );
            return;
        }
        if ( AssetPaths::isUnderDomain( _scratchID, scratchDomain ) == false )
        {
            context.addError( "AutomationScratch.Invalid", "<Scratch as> must sit under %#/ - the scratch domain named by ContentFolders.json _domainRoles (%#)", scratchDomain, _scratchID );
            return;
        }
        if ( AssetPaths::isScratchAssetID( _sourceID ) )
        {
            context.addError( "AutomationScratch.Invalid", "<Scratch from> must be a tracked folder, not another scratch copy (%#)", _sourceID );
            return;
        }
        return;
    }

    string AutomationScratch::rebaseText( string_view text, string_view fromID, string_view toID )
    {
        string result;
        result.reserve( text.size() );
        size_t cursor = 0;
        while ( cursor < text.size() )
        {
            const size_t hit = text.find( fromID, cursor );
            if ( hit == string_view::npos || fromID.empty() )
                break;
            const size_t end            = hit + fromID.size();
            const bool   bStartBoundary = hit == 0 || AssetPaths::isAssetIDChar( text[hit - 1] ) == false;
            const bool   bEndBoundary   = end == text.size() || text[end] == '/' || AssetPaths::isAssetIDChar( text[end] ) == false;
            const bool   bAtBoundary    = bStartBoundary && bEndBoundary;
            result.append( text.substr( cursor, hit - cursor ) );
            result.append( bAtBoundary ? toID : fromID );
            cursor = end;
        }
        result.append( text.substr( cursor ) ); // 찾은 끝(`hit + fromID.size()`)은 글 길이를 넘지 않는다
        return result;
    }
} // namespace sw
