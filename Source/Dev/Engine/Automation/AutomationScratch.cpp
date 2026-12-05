#include "pch.h"

#include "Dev/Engine/Automation/AutomationScratch.h"

#include "Core/File/PathText.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Content/AssetPaths.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    void AutomationScratchFolder::validate( ValidationContext& context ) const
    {
        fixed_string<constant::buffer::kMax64> scratchPrefix;
        formatstring( scratchPrefix.data(), scratchPrefix.capacity(), "%#/", AutomationScratch::kScratchDomain );
        if ( _sourceID.empty() || _scratchID.empty() )
        {
            context.addError( "AutomationScratch.Invalid", "<Scratch> needs from=\"<asset id>\" and as=\"scratch/<name>\"" );
            return;
        }
        const bool bLeavesTree = PathText::hasParentComponent( _sourceID ) || PathText::hasParentComponent( _scratchID );
        if ( bLeavesTree )
        {
            context.addError( "AutomationScratch.Invalid", "<Scratch> ids may not use '..'" );
            return;
        }
        if ( StringUtil::startsWith( _scratchID, scratchPrefix ) == false )
        {
            context.addError( "AutomationScratch.Invalid", "<Scratch as> must sit under scratch/ (%#)", _scratchID );
            return;
        }
        if ( StringUtil::startsWith( _sourceID, scratchPrefix ) )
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
