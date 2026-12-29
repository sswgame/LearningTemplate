#include "pch.h"

#include "Editor/Automation/EditorScenarioStepValidation.h"

#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"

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
                return unexpected( Error{ Error::Type::InvalidArgument, "anchor must be 'x,y' in 0..1 (0.5,0.5 is the centre)" } );
            }

            /** @brief 수정자 글을 봅니다. 모르는 낱말이면 그 글이 대상인 오류입니다. */
            [[nodiscard]] static expected<void> validateModifiers( const string& mods )
            {
                ModifierKey mask = ModifierKey::None;
                if ( EditorScenarioStepValidation::parseModifiers( mods, mask ) )
                    return {};
                return unexpected( Error{ Error::Type::InvalidArgument, "mods must be ctrl, shift or alt joined with '+'", mods } );
            }
        };
    } // namespace

    bool EditorScenarioStepValidation::parseModifiers( string_view mods, ModifierKey& outMask )
    {
        outMask = ModifierKey::None;
        if ( mods.empty() )
            return true;
        // 낱말 가르기는 키 묶음(`splitKeyChord`)과 같은 길이다. 이름 → 비트만 여기서 한다(이 파일은 ImGui 키를 모른다).
        vector<string_view> listToken;
        if ( splitKeyChord( mods, listToken ) == false )
            return false;
        for ( const string_view token : listToken )
        {
            if ( StringUtil::equals( token, "ctrl" ) )
                outMask |= ModifierKey::Ctrl;
            else if ( StringUtil::equals( token, "shift" ) )
                outMask |= ModifierKey::Shift;
            else if ( StringUtil::equals( token, "alt" ) )
                outMask |= ModifierKey::Alt;
            else
                return false;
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
        return true; // 빈 글도 빈 토큰이라 위에서 거절했다
    }

    expected<void> EditorScenarioStepValidation::validateClick( const AutomationStep& step )
    {
        using Internal                         = EditorScenarioStepValidationInternal;
        const expected<EditorClickParams> read = step.readProperties<EditorClickParams>();
        if ( read.has_value() == false )
            return unexpected( read.error() );
        const EditorClickParams& params = *read;
        if ( params._count == 2 && params._state != EditorPressState::Tap )
            return unexpected( Error{ Error::Type::InvalidArgument, "count=\"2\" (double click) needs a whole click - drop state" } );
        return Internal::validateAnchor( params._anchor ).and_then( [&]
        { return Internal::validateModifiers( params._mods ); } );
    }

    expected<void> EditorScenarioStepValidation::validateDrag( const AutomationStep& step )
    {
        using Internal                        = EditorScenarioStepValidationInternal;
        const expected<EditorDragParams> read = step.readProperties<EditorDragParams>();
        if ( read.has_value() == false )
            return unexpected( read.error() );
        const EditorDragParams& params    = *read;
        const bool              bHasDelta = params._dx.has_value() || params._dy.has_value();
        if ( params._toMark.empty() == false && bHasDelta )
            return unexpected( Error{ Error::Type::InvalidArgument, "give either toMark or dx/dy, not both" } );
        return Internal::validateAnchor( params._anchor ).and_then( [&]
        { return Internal::validateModifiers( params._mods ); } );
    }

    expected<void> EditorScenarioStepValidation::validateHover( const AutomationStep& step )
    {
        using Internal                         = EditorScenarioStepValidationInternal;
        const expected<EditorHoverParams> read = step.readProperties<EditorHoverParams>();
        if ( read.has_value() == false )
            return unexpected( read.error() );
        const EditorHoverParams& params   = *read;
        const bool               bRelease = params._release.has_value();
        if ( bRelease == ( params._mark.empty() == false ) )
            return unexpected( Error{ Error::Type::InvalidArgument, "give either mark (and anchor) or release=\"true\"" } );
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
            return unexpected( Error{ Error::Type::InvalidArgument, "key must be names joined with '+' (e.g. Enter · Escape · F5 · Ctrl+Z)", params._key } );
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
        return unexpected( Error{ Error::Type::InvalidArgument, "needs file=\"….png\"", params._file } );
    }
} // namespace sw::editor
