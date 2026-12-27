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
            static constexpr const utf8* kKeyContainer  = "_listKey";
            static constexpr const utf8* kTimeAttribute = "_time";
            static constexpr const utf8* kLowAttribute  = "_low";
            static constexpr const utf8* kHighAttribute = "_high";

            static constexpr float32 kMiddle = 0.5f; ///< 두 키의 가운데
        };
    } // namespace

    HapticEffectEditModel::HapticEffectEditModel( CommandStack& stack )
        : CatalogDomainEditModel{ stack, HapticEffectDef::kAssetType, {}, CatalogFieldNaming::Member }
        , _effect{}
        , _listKeyElement{}
    {
    }

    bool HapticEffectEditModel::loadRuntime( string_view text )
    {
        return _effect.loadFromDetachedText( text, getSession().getKindLabel() );
    }

    void HapticEffectEditModel::rebuildRows()
    {
        _listKeyElement.clear();
        if ( isRuntimeLoaded() == false )
        {
            _effect = HapticEffectDef{};
            return;
        }
        collectItems( getDocument().getParsed().getRootIndex(), HapticEffectEditModelInternal::kKeyContainer, _listKeyElement );
        if ( matchRuntimeCount( _listKeyElement.size(), _effect._listKey.size() ) == false )
            _listKeyElement.clear();
    }

    bool HapticEffectEditModel::addKey( uint32 key )
    {
        using Internal = HapticEffectEditModelInternal;
        if ( key >= _listKeyElement.size() )
            return false;
        HapticKeyDef added = _effect._listKey[key];
        if ( key + 1 < _effect._listKey.size() )
        {
            const HapticKeyDef& next = _effect._listKey[key + 1];
            added._time              = MathUtil::lerp( added._time, next._time, Internal::kMiddle );
            added._low               = MathUtil::lerp( added._low, next._low, Internal::kMiddle );
            added._high              = MathUtil::lerp( added._high, next._high, Internal::kMiddle );
        }
        else
        {
            added._time += kNewKeyInterval.toSecondsFloat32();
        }
        return duplicateElement( _listKeyElement[key], {
                                                           makeNumber( Internal::kTimeAttribute, added._time ),
                                                           makeNumber( Internal::kLowAttribute, added._low ),
                                                           makeNumber( Internal::kHighAttribute, added._high ),
                                                       } );
    }

    bool HapticEffectEditModel::removeKey( uint32 key )
    {
        if ( key >= _listKeyElement.size() )
            return false;
        vector<CatalogElementAttribute> listEdit;
        const bool                      bNewFirst = key == 0 && _listKeyElement.size() > 1;
        if ( bNewFirst )
            listEdit.push_back( CatalogElementAttribute{ _listKeyElement[1], HapticEffectEditModelInternal::kTimeAttribute, string( "0" ) } );
        return editElements( listEdit, { _listKeyElement[key] } );
    }

    void HapticEffectEditModel::collectCurves( uint32 sampleCount, vector<float32>& outListLow, vector<float32>& outListHigh ) const
    {
        outListLow.clear();
        outListHigh.clear();
        if ( sampleCount < 2 || _effect._listKey.empty() )
            return;
        outListLow.reserve( sampleCount );
        outListHigh.reserve( sampleCount );
        HapticEffectDef once = _effect; // 반복하는 효과는 끝 시각이 0 초로 감긴다 — 곡선은 한 번의 재생이다
        once._loopMode       = LoopMode::Once;
        const float32 step   = once.getDuration().toSecondsFloat32() / static_cast<float32>( sampleCount - 1 );
        for ( uint32 sample = 0; sample < sampleCount; ++sample )
        {
            const float2 strength = once.evaluate( step * static_cast<float32>( sample ) );
            outListLow.push_back( strength._x );
            outListHigh.push_back( strength._y );
        }
    }
} // namespace sw::editor
