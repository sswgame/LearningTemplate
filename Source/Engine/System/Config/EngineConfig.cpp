#include "pch.h"

#include "Engine/System/Config/EngineConfig.h"

#include "Core/Container/array.h"
#include "Core/Memory/MemoryTag.h"
#include "Core/String/StringBuilder.h"

#include "sw/config/ScriptReadMembers/EngineConfig.gen.h" // 스크립트가 쓰는 멤버 이름을 바꾸면 여기서 컴파일이 멈춘다

#include "Foundation/Network/Security/NetSecurityConstant.h"
#include "Foundation/Reflection/ReflectionValidation.h"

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
        array<uint8, kMemoryTagCount> listedArray{};
        for ( const auto& budget : _budgetMap )
        {
            const MemoryBudgetEntry&                 entry = budget.second;
            MemoryTag                                tag{ MemoryTag::Unknown };
            StringBuilder<constant::buffer::kMax128> detailBuilder;
            detailBuilder.appendFormat( "'%#'", budget.first );
            if ( Memory::tryGetMemoryTagByName( budget.first, tag ) == false )
            {
                context.addError( "MemoryBudgetSettings.Invalid", "_memoryBudget: a budget entry names an unknown memory tag (%#)", detailBuilder.view() );
                return;
            }
            if ( entry._megabytes <= 0.0 )
            {
                context.addError( "MemoryBudgetSettings.Invalid", "_memoryBudget: a budget entry's _megabytes must be a positive number (%#)", detailBuilder.view() );
                return;
            }
            uint8& listed = listedArray[static_cast<uint32>( tag )];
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
            {
                context.addError( "EngineConfig.PatchSignaturePolicyMissing", "_patchSignaturePolicy is not set - write Unsigned or Signed" );
                break;
            }
            case PatchSignaturePolicy::Unsigned:
            {
                if ( bAnyKey )
                    context.addError( "EngineConfig.PatchKeyWithoutSigned", "_patchTrustPublicKeyXHex / _patchTrustPublicKeyYHex are set but _patchSignaturePolicy is Unsigned - set Signed or clear the keys" );
                break;
            }
            case PatchSignaturePolicy::Signed:
            {
                vector<uint8> coordinate;
                if ( NetPublicKey::tryDecodeP256Coordinate( _patchTrustPublicKeyXHex, coordinate ) == false || NetPublicKey::tryDecodeP256Coordinate( _patchTrustPublicKeyYHex, coordinate ) == false )
                    context.addError( "EngineConfig.PatchKeyInvalid", "_patchSignaturePolicy is Signed - _patchTrustPublicKeyXHex and _patchTrustPublicKeyYHex must both be 64 hex digits" );
                break;
            }
        }
    }
} // namespace sw
