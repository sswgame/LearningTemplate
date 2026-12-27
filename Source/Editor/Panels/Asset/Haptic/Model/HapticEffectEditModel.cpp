#include "pch.h"

#include "Editor/Panels/Asset/Haptic/Model/HapticEffectEditModel.h"

#include "Core/Math/MathUtil.h"

namespace sw::editor
{
    namespace
    {
        struct HapticEffectEditModelInternal
        {
            // 원소 · 칸 이름은 런타임 정의(`HapticEffectDef` · `HapticKeyDef`)의 PROPERTY 이름이다.
            static constexpr const utf8* kKeyContainer  = "_keys";
            static constexpr const utf8* kTimeAttribute = "_time";
            static constexpr const utf8* kLowAttribute  = "_low";
            static constexpr const utf8* kHighAttribute = "_high";

            static constexpr float32 kMiddle = 0.5f; ///< 두 키의 가운데
        };
    } // namespace

    HapticEffectEditModel::HapticEffectEditModel( CommandStack& stack )
        : CatalogDomainEditModel{ stack, HapticEffectDef::kAssetType, {}, CatalogFieldNaming::Member }
        , _effect{}
        , _keyElements{}
    {
    }

    bool HapticEffectEditModel::loadRuntime( string_view text )
    {
        return _effect.loadFromDetachedText( text, getSession().getKindLabel() );
    }

    void HapticEffectEditModel::rebuildRows()
    {
        _keyElements.clear();
        if ( isRuntimeLoaded() == false )
        {
            _effect = HapticEffectDef{};
            return;
        }
        collectItems( getDocument().getParsed().getRootIndex(), HapticEffectEditModelInternal::kKeyContainer, _keyElements );
        if ( matchRuntimeCount( _keyElements.size(), _effect._keys.size() ) == false )
            _keyElements.clear();
    }

    bool HapticEffectEditModel::addKey( uint32 key )
    {
        using Internal = HapticEffectEditModelInternal;
        if ( key >= _keyElements.size() )
            return false;
        HapticKeyDef added = _effect._keys[key];
        if ( key + 1 < _effect._keys.size() )
        {
            const HapticKeyDef& next = _effect._keys[key + 1];
            added._time              = MathUtil::lerp( added._time, next._time, Internal::kMiddle );
            added._low               = MathUtil::lerp( added._low, next._low, Internal::kMiddle );
            added._high              = MathUtil::lerp( added._high, next._high, Internal::kMiddle );
        }
        else
        {
            added._time += kNewKeyInterval.toSecondsFloat32();
        }
        return duplicateElement( _keyElements[key], {
                                                        makeNumber( Internal::kTimeAttribute, added._time ),
                                                        makeNumber( Internal::kLowAttribute, added._low ),
                                                        makeNumber( Internal::kHighAttribute, added._high ),
                                                    } );
    }

    bool HapticEffectEditModel::removeKey( uint32 key )
    {
        if ( key >= _keyElements.size() )
            return false;
        vector<CatalogElementAttribute> edits;
        const bool                      bNewFirst = key == 0 && _keyElements.size() > 1;
        if ( bNewFirst )
            edits.push_back( CatalogElementAttribute{ _keyElements[1], HapticEffectEditModelInternal::kTimeAttribute, string( "0" ) } );
        return editElements( edits, { _keyElements[key] } );
    }

    void HapticEffectEditModel::collectCurves( uint32 sampleCount, vector<float32>& outLowList, vector<float32>& outHighList ) const
    {
        outLowList.clear();
        outHighList.clear();
        if ( sampleCount < 2 || _effect._keys.empty() )
            return;
        outLowList.reserve( sampleCount );
        outHighList.reserve( sampleCount );
        HapticEffectDef once = _effect; // 반복하는 효과는 끝 시각이 0 초로 감긴다 — 곡선은 한 번의 재생이다
        once._loopMode       = LoopMode::Once;
        const float32 step   = once.getDuration().toSecondsFloat32() / static_cast<float32>( sampleCount - 1 );
        for ( uint32 sample = 0; sample < sampleCount; ++sample )
        {
            const float2 strength = once.evaluate( step * static_cast<float32>( sample ) );
            outLowList.push_back( strength._x );
            outHighList.push_back( strength._y );
        }
    }
} // namespace sw::editor
