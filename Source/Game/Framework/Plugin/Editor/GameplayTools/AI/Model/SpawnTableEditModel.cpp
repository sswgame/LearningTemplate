#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/AI/Model/SpawnTableEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

namespace sw::editor
{
    namespace
    {
        struct SpawnTableEditModelInternal
        {
            // 원소 · 칸 이름은 런타임 로더(`SpawnTable::loadRoot`, `SpawnEntryDef` · `FloatCurveKey` 의 PROPERTY 이름)가 읽는 철자다.
            static constexpr const utf8* kEntryElement     = "Entry";
            static constexpr const utf8* kCurveElement     = "Curve";
            static constexpr const utf8* kKeyElement       = "Key";
            static constexpr const utf8* kMinTimeAttribute = "minTime";
            static constexpr const utf8* kTimeAttribute    = "time";

            static constexpr float32 kTimePrecision = 10.0f; ///< 시각은 이 분의 1 초 단위로 적는다(끌기가 긴 소수를 남기지 않게)
            static constexpr float32 kMinViewSpan   = 10.0f; ///< 모두 0 초에 시작하는 표도 보이는 가장 짧은 시간축(초)
            static constexpr float32 kViewPadScale  = 1.25f; ///< 가장 늦은 시각 뒤에 두는 여유(배)

            /** @brief 시각 @p time 을 옮겨 적는 단위에 맞춥니다. 0 앞으로는 가지 않는다. */
            static float32 moveTime( float32 time, float32 delta ) { return MathUtil::round( MathUtil::max( 0.0f, time + delta ) * kTimePrecision ) / kTimePrecision; }
        };
    } // namespace

    SpawnTableEditModel::SpawnTableEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogDomainEditModel{ stack, SpawnTable::kAssetType, std::move( readInteraction ) }
        , _table{}
        , _listEntryElement{}
        , _listKeyElement{}
    {
    }

    bool SpawnTableEditModel::loadRuntime( string_view text )
    {
        return _table.loadFromDetachedText( text, getSession().getTypeLabel() );
    }

    void SpawnTableEditModel::rebuildRows()
    {
        using Internal = SpawnTableEditModelInternal;
        _listEntryElement.clear();
        _listKeyElement.clear();
        if ( isRuntimeLoaded() == false )
            return;
        const CatalogXMLText& parsed = getDocument().getParsed();
        vector<int32>         listEntry;
        collectChildren( parsed.getRootIndex(), Internal::kEntryElement, listEntry );
        if ( matchRuntimeCount( listEntry.size(), _table.getEntries().size() ) == false )
            return;

        // `<Curve>` 가 둘 이상이면 마지막 것이 표의 곡선이다(로더가 앞 키를 비우고 읽는다). 런타임은 키를 시각 순으로 세우므로 원소도 그 순서로 든다.
        vector<int32> listCurve;
        vector<int32> listKey;
        collectChildren( parsed.getRootIndex(), Internal::kCurveElement, listCurve );
        if ( listCurve.empty() == false )
            collectChildren( listCurve.back(), Internal::kKeyElement, listKey );
        if ( matchRuntimeCount( listKey.size(), _table.getCurve()._listKey.size() ) == false )
            return;
        VectorUtil::sort<SortStability::Stable>( listKey, [&parsed]( int32 left, int32 right )
        { return findNumber( parsed.getElement( left ), Internal::kTimeAttribute ).value_or( 0.0f ) < findNumber( parsed.getElement( right ), Internal::kTimeAttribute ).value_or( 0.0f ); } );
        _listEntryElement = std::move( listEntry );
        _listKeyElement   = std::move( listKey );
    }

    SpawnTableRootParams SpawnTableEditModel::makeRootParams() const
    {
        SpawnTableRootParams params;
        params._pacing          = _table.getPacing();
        params._budgetPerMinute = _table.getBudgetPerMinute();
        params._maxBudget       = _table.getMaxBudget();
        params._startBudget     = _table.getStartBudget();
        params._bRefund         = _table.isRefundOnDespawn();
        params._minInterval     = _table.getMinInterval();
        params._maxInterval     = _table.getMaxInterval();
        params._maxAlive        = _table.getMaxAlive();
        return params;
    }

    float32 SpawnTableEditModel::computeViewEnd() const
    {
        using Internal = SpawnTableEditModelInternal;
        float32 last   = 0.0f;
        for ( const SpawnEntryDef& entry : _table.getEntries() )
        {
            last = MathUtil::max( last, entry._minTime.toSecondsFloat32() );
        }
        for ( const FloatCurveKey& key : _table.getCurve()._listKey )
        {
            last = MathUtil::max( last, key._time );
        }
        return MathUtil::max( last * Internal::kViewPadScale, Internal::kMinViewSpan );
    }

    bool SpawnTableEditModel::moveEntryStart( uint32 entry, float32 delta )
    {
        using Internal = SpawnTableEditModelInternal;
        if ( entry >= _listEntryElement.size() )
            return false;
        const float32 current = _table.getEntries()[entry]._minTime.toSecondsFloat32();
        const float32 moved   = Internal::moveTime( current, delta );
        return moved != current && setAttributes( _listEntryElement[entry], { makeNumber( Internal::kMinTimeAttribute, moved ) } );
    }

    bool SpawnTableEditModel::moveCurveKey( uint32 key, float32 delta )
    {
        using Internal = SpawnTableEditModelInternal;
        if ( key >= _listKeyElement.size() )
            return false;
        const float32 current = _table.getCurve()._listKey[key]._time;
        const float32 moved   = Internal::moveTime( current, delta );
        return moved != current && setAttributes( _listKeyElement[key], { makeNumber( Internal::kTimeAttribute, moved ) } );
    }
} // namespace sw::editor
