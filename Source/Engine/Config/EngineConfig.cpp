#include "pch.h"

#include "Engine/Config/EngineConfig.h"

#include "Core/Base/CharUtil.h"
#include "Core/Container/array.h"
#include "Core/Memory/MemoryTag.h"
#include "Core/String/StringBuilder.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct EngineConfigInternal
        {
            static constexpr size_t kPatchKeyCoordinateHexLength = 64; ///< P-256 좌표 하나(32 바이트)의 16 진 길이(`PackPatchTrust::resolve` 가 같은 길이로 푼다)

            [[nodiscard]] static bool isCoordinateHex( string_view text )
            {
                if ( text.size() != kPatchKeyCoordinateHexLength )
                    return false;
                for ( const utf8 letter : text )
                {
                    if ( CharUtil::isHexDigit( letter ) == false )
                        return false;
                }
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    void InputSettings::validate( ValidationContext& context ) const
    {
        if ( _uiStickNavigateMagnitude <= _uiStickReleaseMagnitude )
            context.addError( "InputSettings.StickReleaseNotBelowNavigate", "_input stick release %# must be below navigate %#", _uiStickReleaseMagnitude, _uiStickNavigateMagnitude );
        if ( _triggerPressThreshold <= _triggerDeadzone )
            context.addError( "InputSettings.TriggerPressNotAboveDeadzone", "_input._triggerPressThreshold %# must be above _triggerDeadzone %#", _triggerPressThreshold, _triggerDeadzone );
        if ( _navRepeatDelay < _navRepeatRate )
            context.addError( "InputSettings.NavRepeatRateAboveDelay", "_input repeat rate %# s must not exceed delay %# s", _navRepeatRate.toSeconds(), _navRepeatDelay.toSeconds() );
    }

    void MemoryBudgetSettings::validate( ValidationContext& context ) const
    {
        array<uint8, kMemoryTagCount> arrListed{};
        for ( const auto& budget : _mapBudget )
        {
            const MemoryBudgetEntry&                 entry = budget.second;
            MemoryTag                                tag{ MemoryTag::Unknown };
            StringBuilder<constant::buffer::kMax128> detailBuilder;
            detailBuilder.appendFormat( "'%#'", budget.first );
            if ( tryFindMemoryTagByName( budget.first, tag ) == false )
            {
                context.addError( "MemoryBudgetSettings.Invalid", "_memoryBudget: a budget entry names an unknown memory tag (%#)", detailBuilder.view() );
                return;
            }
            if ( entry._megabytes <= 0.0 )
            {
                context.addError( "MemoryBudgetSettings.Invalid", "_memoryBudget: a budget entry's _megabytes must be a positive number (%#)", detailBuilder.view() );
                return;
            }
            uint8& listed = arrListed[static_cast<uint32>( tag )];
            if ( listed == SW_TRUE ) // 태그 이름은 대소문자를 무시하므로 표의 키가 달라도 같은 태그일 수 있다
            {
                context.addError( "MemoryBudgetSettings.Invalid", "_memoryBudget: a budget entry lists its tag twice (%#)", detailBuilder.view() );
                return;
            }
            listed = SW_TRUE;
        }
    }

    void EngineConfig::validate( ValidationContext& context ) const
    {
        _audio.validate( context );
        _render.validate( context );
        _input.validate( context );
        _netSendThrottle.validate( context );
        _memoryBudget.validate( context );

        const bool bAnyKey = _patchTrustPublicKeyXHex.empty() == false || _patchTrustPublicKeyYHex.empty() == false;
        switch ( _patchSignaturePolicy )
        {
            case PatchSignaturePolicy::None:
                context.addError( "EngineConfig.PatchSignaturePolicyMissing", "_patchSignaturePolicy is not set - write Unsigned or Signed" );
                break;
            case PatchSignaturePolicy::Unsigned:
                if ( bAnyKey )
                    context.addError( "EngineConfig.PatchKeyWithoutSigned", "_patchTrustPublicKeyXHex / _patchTrustPublicKeyYHex are set but _patchSignaturePolicy is Unsigned - set Signed or clear the keys" );
                break;
            case PatchSignaturePolicy::Signed:
                if ( EngineConfigInternal::isCoordinateHex( _patchTrustPublicKeyXHex ) == false || EngineConfigInternal::isCoordinateHex( _patchTrustPublicKeyYHex ) == false )
                    context.addError( "EngineConfig.PatchKeyInvalid", "_patchSignaturePolicy is Signed - _patchTrustPublicKeyXHex and _patchTrustPublicKeyYHex must both be 64 hex digits" );
                break;
        }
    }
} // namespace sw
