#include "pch.h"

#include "Editor/Automation/EditorScenarioStepValidation.h"

#include "Core/String/StringUtil.h"

#include "Dev/Engine/Automation/AutomationScenario.h"

namespace sw::editor
{
    namespace
    {
        struct EditorScenarioStepValidationInternal
        {
            /** @brief 레이블 안의 위치(0..1)인지 봅니다. 아니면 그 이유입니다. */
            [[nodiscard]] static expected<void> validateAnchor( const float2& anchor )
            {
                const bool bXInRange = 0.0f <= anchor._x && anchor._x <= 1.0f;
                const bool bYInRange = 0.0f <= anchor._y && anchor._y <= 1.0f;
                if ( bXInRange && bYInRange )
                    return {};
                return unexpected( Error{ ErrorKind::InvalidArgument, "anchor must be 'x,y' in 0..1 (0.5,0.5 is the centre)" } );
            }

            /** @brief 수정자 글을 봅니다. 모르는 낱말이면 그 글이 대상인 오류입니다. */
            [[nodiscard]] static expected<void> validateModifiers( const string& mods )
            {
                uint8 mask = 0;
                if ( EditorScenarioStepValidation::parseModifiers( mods, mask ) )
                    return {};
                return unexpected( Error{ ErrorKind::InvalidArgument, "mods must be ctrl, shift or alt joined with '+'", mods } );
            }
        };
    } // namespace

    bool EditorScenarioStepValidation::parseModifiers( string_view mods, uint8& outMask )
    {
        outMask = 0;
        if ( mods.empty() )
            return true;
        size_t begin = 0;
        while ( begin <= mods.size() )
        {
            const size_t      plus  = mods.find( '+', begin );
            const size_t      end   = plus == string_view::npos ? mods.size() : plus;
            const string_view token = mods.substr( begin, end - begin );
            if ( StringUtil::equals( token, "ctrl" ) )
                outMask |= EditorModifierBit::kCtrl;
            else if ( StringUtil::equals( token, "shift" ) )
                outMask |= EditorModifierBit::kShift;
            else if ( StringUtil::equals( token, "alt" ) )
                outMask |= EditorModifierBit::kAlt;
            else
                return false;
            if ( plus == string_view::npos )
                break;
            begin = plus + 1;
        }
        return true;
    }

    bool EditorScenarioStepValidation::splitKeyChord( string_view chord, vector<string_view>& outListToken )
    {
        outListToken.clear();
        size_t begin = 0;
        while ( begin <= chord.size() )
        {
            const size_t      plus  = chord.find( '+', begin );
            const size_t      end   = plus == string_view::npos ? chord.size() : plus;
            const string_view token = chord.substr( begin, end - begin );
            if ( token.empty() )
                return false;
            outListToken.push_back( token );
            if ( plus == string_view::npos )
                break;
            begin = plus + 1;
        }
        return outListToken.empty() == false;
    }

    expected<void> EditorScenarioStepValidation::validateClick( const AutomationStep& step )
    {
        using Internal                         = EditorScenarioStepValidationInternal;
        const expected<EditorClickParams> read = step.readProperties<EditorClickParams>();
        if ( read.has_value() == false )
            return unexpected( read.error() );
        const EditorClickParams& params = *read;
        if ( params._count == 2 && params._state != EditorPressState::Tap )
            return unexpected( Error{ ErrorKind::InvalidArgument, "count=\"2\" (double click) needs a whole click - drop state" } );
        return Internal::validateAnchor( params._anchor ).and_then( [&]()
        { return Internal::validateModifiers( params._mods ); } );
    }

    expected<void> EditorScenarioStepValidation::validateDrag( const AutomationStep& step )
    {
        using Internal                        = EditorScenarioStepValidationInternal;
        const expected<EditorDragParams> read = step.readProperties<EditorDragParams>();
        if ( read.has_value() == false )
            return unexpected( read.error() );
        const EditorDragParams& params    = *read;
        const bool              bHasDelta = step.findAttribute( "dx" ) != nullptr || step.findAttribute( "dy" ) != nullptr;
        if ( params._toMark.empty() == false && bHasDelta )
            return unexpected( Error{ ErrorKind::InvalidArgument, "give either toMark or dx/dy, not both" } );
        return Internal::validateAnchor( params._anchor ).and_then( [&]()
        { return Internal::validateModifiers( params._mods ); } );
    }

    expected<void> EditorScenarioStepValidation::validateHover( const AutomationStep& step )
    {
        using Internal                         = EditorScenarioStepValidationInternal;
        const expected<EditorHoverParams> read = step.readProperties<EditorHoverParams>( { "release" } );
        if ( read.has_value() == false )
            return unexpected( read.error() );
        const EditorHoverParams& params   = *read;
        const bool               bRelease = step.findAttribute( "release" ) != nullptr;
        if ( bRelease == ( params._mark.empty() == false ) )
            return unexpected( Error{ ErrorKind::InvalidArgument, "give either mark (and anchor) or release=\"true\"" } );
        return Internal::validateAnchor( params._anchor );
    }

    expected<void> EditorScenarioStepValidation::validateKey( const AutomationStep& step )
    {
        const expected<EditorKeyParams> read = step.readProperties<EditorKeyParams>();
        if ( read.has_value() == false )
            return unexpected( read.error() );
        const EditorKeyParams& params = *read;
        vector<string_view>    listToken;
        if ( splitKeyChord( params._key, listToken ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "key must be names joined with '+' (e.g. Enter · Escape · F5 · Ctrl+Z)", params._key } );
        return {};
    }

    expected<void> EditorScenarioStepValidation::validateCapture( const AutomationStep& step )
    {
        const expected<EditorCaptureParams> read = step.readProperties<EditorCaptureParams>();
        if ( read.has_value() == false )
            return unexpected( read.error() );
        const EditorCaptureParams& params = *read;
        if ( StringUtil::endsWith( params._file, ".png", TextCase::IgnoreCase ) )
            return {};
        return unexpected( Error{ ErrorKind::InvalidArgument, "needs file=\"….png\"", params._file } );
    }
} // namespace sw::editor
