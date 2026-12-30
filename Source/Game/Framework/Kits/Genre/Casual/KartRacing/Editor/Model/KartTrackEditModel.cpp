#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/Editor/Model/KartTrackEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLFields.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 표지 종류 하나가 트랙 정의의 어느 목록 칸인가입니다(`Of`). 원소 이름 · 속성 이름은 그 칸에서 나온다. */
        struct KartMarkerOps
        {
            static constexpr float32 kMargin       = 0.0f; ///< 결승선에서 떨어져야 하는 한 바퀴 비율
            static constexpr bool    kHasFieldRows = true; ///< `at` 말고도 고칠 칸이 있는가(반사 칸 줄 · 옆 비킴)

            template <KartMarkerType Type>
            struct Of;
        };

        template <>
        struct KartMarkerOps::Of<KartMarkerType::Checkpoint> : KartMarkerOps
        {
            using Def = KartCheckpointDef;

            static constexpr auto    kList         = &KartTrackDef::_listCheckpointDef;
            static constexpr float32 kMargin       = KartTrackEditModel::kCheckpointMargin;
            static constexpr bool    kHasFieldRows = false; ///< 칸이 `at` 하나이고 시간축에서 끈다
        };

        template <>
        struct KartMarkerOps::Of<KartMarkerType::Coin> : KartMarkerOps
        {
            using Def = KartTrackSpotDef;

            static constexpr auto kList = &KartTrackDef::_listCoin;
        };

        template <>
        struct KartMarkerOps::Of<KartMarkerType::ItemBox> : KartMarkerOps
        {
            using Def = KartTrackSpotDef;

            static constexpr auto kList = &KartTrackDef::_listItemBox;
        };

        template <>
        struct KartMarkerOps::Of<KartMarkerType::BoostPad> : KartMarkerOps
        {
            using Def = KartBoostPadDef;

            static constexpr auto kList = &KartTrackDef::_listBoostPad;
        };

        struct KartTrackEditModelInternal
        {
            /** @brief 한 바퀴 비율은 이 분의 1 단위로 적는다(끌기가 긴 소수를 남기지 않게). */
            static constexpr float32 kAtPrecision = 1000.0f;

            /** @brief 표지 종류 하나를 읽고 고치는 함수들입니다. */
            struct MarkerTypeRow
            {
                using TypeFunction  = const TypeInfo* ( * )();
                using ValueFunction = const void* ( * )( const KartTrackDef& def, uint32 index );
                using NameFunction  = string ( * )();

                NameFunction  _pFindElementName;     ///< `<Track>` 아래 원소 이름
                NameFunction  _pFindAtAttribute;     ///< 그 종류 정의의 `_at` 속성 이름
                NameFunction  _pFindOffsetAttribute; ///< 그 종류 정의의 `_offset` 속성 이름(칸이 없으면 nullptr)
                TypeFunction  _pFindType;            ///< 없으면 반사 칸 줄이 없는 종류다
                ValueFunction _pFindValue;           ///< 런타임 목록의 @p index 번째 값(없으면 nullptr)
                float32       _margin;
            };

            template <auto Member>
            static const void* findListValue( const KartTrackDef& def, uint32 index )
            {
                return VectorUtil::findAt( def.*Member, static_cast<int32>( index ) );
            }

            /** @brief 종류 @p type 의 줄입니다. 새 종류의 특수화(`KartMarkerOps::Of`)가 없으면 컴파일이 멈춘다. */
            static const MarkerTypeRow& getMarkerTypeRow( KartMarkerType type )
            {
                static constexpr auto kArrRow = EnumArray<KartMarkerType, MarkerTypeRow>::makeEach( []( auto key )
                {
                    using Marker = KartMarkerOps::Of<decltype( key )::value>;
                    using Def    = typename Marker::Def;
                    MarkerTypeRow row{ &XMLFields::getMemberAttributeName<Marker::kList>, &XMLFields::getMemberAttributeName<&Def::_at>, nullptr, nullptr, nullptr, Marker::kMargin };
                    if constexpr ( Marker::kHasFieldRows )
                    {
                        row._pFindOffsetAttribute = &XMLFields::getMemberAttributeName<&Def::_offset>;
                        row._pFindType            = &Def::StaticType;
                        row._pFindValue           = &findListValue<Marker::kList>;
                    }
                    return row;
                } );
                return kArrRow[type];
            }

            static float32 roundAt( float32 at ) { return MathUtil::roundToFraction( at, kAtPrecision ); }

            /** @brief 끈 비율(`clampDrag`)을 적는 단위에 맞춥니다. 움직이지 않았으면 원래 값 그대로다(긴 소수로 적힌 값을 맞추다 반대로 옮기지 않는다). */
            static float32 dragAt( float32 at, float32 deltaAt, float32 low, float32 high )
            {
                const float32 moved = KartTrackEditModel::clampDrag( at, deltaAt, low, high );
                return moved == at ? at : roundAt( moved );
            }
        };
    } // namespace

    KartTrackEditModel::KartTrackEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogRuntimeEditModel<KartTrackCatalog>{ stack, std::move( readInteraction ) }
        , _listTrack{}
    {
    }

    void KartTrackEditModel::rebuildRows()
    {
        _listTrack.clear();
        if ( isRuntimeLoaded() == false )
            return;
        vector<int32> listTrack;
        collectChildren( getDocument().getParsed().getRootIndex(), KartTrackCatalog::kTrackElement, listTrack );
        // 로더는 `<Track>` 을 문서 순서로 모두 넣는다(하나라도 틀리면 카탈로그 전체가 실패한다) — 번호로 짝짓는다. 수가 다르면 짝을 믿을 수 없어 행을 비운다.
        if ( matchRuntimeCount( listTrack.size(), _runtime.getCount() ) == false )
            return;
        _listTrack.resize( listTrack.size() );
        for ( size_t index = 0; index < listTrack.size(); ++index )
        {
            Row&                row = _listTrack[index];
            const KartTrackDef& def = _runtime.getAt( index );
            row._element            = listTrack[index];
            collectChildren( row._element, XMLFields::getFieldAttributeName( &KartTrackDef::_listPoint ), row._listPoint );
            if ( matchRuntimeCount( row._listPoint.size(), def._listControlPoint.size() ) == false )
            {
                _listTrack.clear();
                return;
            }
            collectMarkers( row._element, row );
            // 조절점이 없는 트랙은 씬의 스플라인을 중심선으로 쓴다 — 여기서는 세울 길이 없다. 세우지 못한 길(길이 0)의 까닭은 트랙이 남기고 창은 길이 0 으로 보인다.
            if ( def._listControlPoint.empty() == false )
                (void)row._path.initialize( def );
        }
    }

    void KartTrackEditModel::collectMarkers( int32 trackElement, Row& outRow ) const
    {
        using Internal = KartTrackEditModelInternal;
        outRow._listMarker.clear();
        outRow._listSurface.clear();
        const CatalogXMLText& parsed = getDocument().getParsed();
        vector<int32>         listElement;
        for ( const KartMarkerType type : EnumRange<KartMarkerType>{} )
        {
            const Internal::MarkerTypeRow& typeRow = Internal::getMarkerTypeRow( type );
            collectChildren( trackElement, typeRow._pFindElementName(), listElement );
            const string atName     = typeRow._pFindAtAttribute();
            const string offsetName = typeRow._pFindOffsetAttribute != nullptr ? typeRow._pFindOffsetAttribute() : string();
            for ( uint32 index = 0; index < static_cast<uint32>( listElement.size() ); ++index )
            {
                const int32              element = listElement[index];
                const CatalogXMLElement& marker  = parsed.getElement( element );
                const optional<float32>  at      = findNumber( marker, atName );
                if ( at.has_value() == false )
                    continue; // 로더가 읽은 문서라 `at` 은 있다(Required) — 없으면 그 원소를 행으로 보이지 않는다
                Row::MarkerRow row;
                row._at      = *at;
                row._offset  = offsetName.empty() ? 0.0f : findNumber( marker, offsetName ).value_or( 0.0f );
                row._element = element;
                row._index   = index;
                row._type    = type;
                outRow._listMarker.push_back( row );
            }
        }
        collectChildren( trackElement, XMLFields::getFieldAttributeName( &KartTrackDef::_listSurfaceZone ), listElement );
        const string fromName = XMLFields::getFieldAttributeName( &KartSurfaceZoneDef::_from );
        const string toName   = XMLFields::getFieldAttributeName( &KartSurfaceZoneDef::_to );
        for ( uint32 zone = 0; zone < static_cast<uint32>( listElement.size() ); ++zone )
        {
            const CatalogXMLElement& surface = parsed.getElement( listElement[zone] );
            const optional<float32>  from    = findNumber( surface, fromName );
            const optional<float32>  to      = findNumber( surface, toName );
            const bool               bSpan   = from.has_value() && to.has_value() && *from < *to;
            if ( bSpan )
                outRow._listSurface.push_back( Row::SurfaceRow{ *from, *to, listElement[zone], zone } );
        }
    }

    const KartTrackEditModel::Row* KartTrackEditModel::findTrack( uint32 track ) const
    {
        return track < _listTrack.size() ? &_listTrack[track] : nullptr;
    }

    float32 KartTrackEditModel::getTrackLength( uint32 track ) const
    {
        const Row* pTrack = findTrack( track );
        return pTrack != nullptr && pTrack->_path.isValid() ? pTrack->_path.getLength() : 0.0f;
    }

    bool KartTrackEditModel::setPointPosition( uint32 track, uint32 point, float32 x, float32 z )
    {
        const Row* pTrack = findTrack( track );
        if ( pTrack == nullptr || point >= pTrack->_listPoint.size() )
            return false;
        return setAttributes( pTrack->_listPoint[point], { makeNumber( XMLFields::getFieldAttributeName( &KartTrackPointDef::_x ), x ),
                                                           makeNumber( XMLFields::getFieldAttributeName( &KartTrackPointDef::_z ), z ) } );
    }

    bool KartTrackEditModel::addPoint( uint32 track )
    {
        const Row* pTrack = findTrack( track );
        if ( pTrack == nullptr || pTrack->_listPoint.size() < kMinPointCount )
            return false;
        // 새 `<Point>` 는 트랙의 마지막 자식이라 조절점 순서의 끝이다 — 마지막 점과 첫 점을 잇는 닫는 구간의 가운데에 놓는다.
        const vector<float3>&          listPoint = _runtime.getAt( track )._listControlPoint;
        const float3                   middle    = ( listPoint.back() + listPoint.front() ) * 0.5f;
        vector<CatalogXMLNewAttribute> listAttribute;
        listAttribute.push_back( makeNumber( XMLFields::getFieldAttributeName( &KartTrackPointDef::_x ), middle._x ) );
        if ( middle._y != 0.0f )
            listAttribute.push_back( makeNumber( XMLFields::getFieldAttributeName( &KartTrackPointDef::_y ), middle._y ) ); // 평지 코스에는 높이를 적지 않는다(적지 않으면 0)
        listAttribute.push_back( makeNumber( XMLFields::getFieldAttributeName( &KartTrackPointDef::_z ), middle._z ) );
        return addElement( pTrack->_element, XMLFields::getFieldAttributeName( &KartTrackDef::_listPoint ), listAttribute );
    }

    bool KartTrackEditModel::removePoint( uint32 track, uint32 point )
    {
        const Row* pTrack     = findTrack( track );
        const bool bRemovable = pTrack != nullptr && point < pTrack->_listPoint.size() && pTrack->_listPoint.size() > kMinPointCount;
        return bRemovable && removeElement( pTrack->_listPoint[point] );
    }

    optional<uint32> KartTrackEditModel::addMarker( uint32 track, KartMarkerType type, float32 at )
    {
        using Internal    = KartTrackEditModelInternal;
        const Row* pTrack = findTrack( track );
        if ( pTrack == nullptr )
            return nullopt;
        const Internal::MarkerTypeRow& typeRow = Internal::getMarkerTypeRow( type );
        const float32                  placed  = MathUtil::clamp( Internal::roundAt( at ), typeRow._margin, 1.0f - typeRow._margin );
        if ( addElement( pTrack->_element, typeRow._pFindElementName(), { makeNumber( typeRow._pFindAtAttribute(), placed ) } ) == false )
            return nullopt;
        // 행을 다시 지었다 — 새 표지는 그 종류의 마지막 원소다
        const Row* pRebuilt = findTrack( track );
        if ( pRebuilt == nullptr )
            return nullopt;
        for ( uint32 marker = static_cast<uint32>( pRebuilt->_listMarker.size() ); marker > 0; --marker )
        {
            if ( pRebuilt->_listMarker[marker - 1]._type == type )
                return marker - 1;
        }
        return nullopt;
    }

    bool KartTrackEditModel::moveMarker( uint32 track, uint32 marker, float32 deltaAt )
    {
        using Internal    = KartTrackEditModelInternal;
        const Row* pTrack = findTrack( track );
        if ( pTrack == nullptr || marker >= pTrack->_listMarker.size() )
            return false;
        const Row::MarkerRow&          row     = pTrack->_listMarker[marker];
        const Internal::MarkerTypeRow& typeRow = Internal::getMarkerTypeRow( row._type );
        const float32                  at      = Internal::dragAt( row._at, deltaAt, typeRow._margin, 1.0f - typeRow._margin );
        return at != row._at && setAttributes( row._element, { makeNumber( typeRow._pFindAtAttribute(), at ) } );
    }

    bool KartTrackEditModel::removeMarker( uint32 track, uint32 marker )
    {
        const Row* pTrack = findTrack( track );
        return pTrack != nullptr && marker < pTrack->_listMarker.size() && removeElement( pTrack->_listMarker[marker]._element );
    }

    optional<CatalogFieldSource> KartTrackEditModel::findMarkerParams( uint32 track, uint32 marker ) const
    {
        using Internal    = KartTrackEditModelInternal;
        const Row* pTrack = findTrack( track );
        if ( pTrack == nullptr || marker >= pTrack->_listMarker.size() )
            return nullopt;
        const Row::MarkerRow&          row     = pTrack->_listMarker[marker];
        const Internal::MarkerTypeRow& typeRow = Internal::getMarkerTypeRow( row._type );
        const void*                    pValue  = typeRow._pFindValue != nullptr ? typeRow._pFindValue( _runtime.getAt( track ), row._index ) : nullptr;
        if ( pValue == nullptr )
            return nullopt;
        return CatalogFieldSource{ typeRow._pFindType(), pValue, row._element };
    }

    optional<CatalogFieldSource> KartTrackEditModel::findSurfaceParams( uint32 track, uint32 surface ) const
    {
        const Row* pTrack = findTrack( track );
        if ( pTrack == nullptr || surface >= pTrack->_listSurface.size() )
            return nullopt;
        const Row::SurfaceRow&    row   = pTrack->_listSurface[surface];
        const KartSurfaceZoneDef* pZone = VectorUtil::findAt( _runtime.getAt( track )._listSurfaceZone, static_cast<int32>( row._zone ) );
        if ( pZone == nullptr )
            return nullopt;
        return CatalogFieldSource{ KartSurfaceZoneDef::StaticType(), pZone, row._element };
    }

    optional<uint32> KartTrackEditModel::addSurface( uint32 track, float32 at, float32 length )
    {
        using Internal    = KartTrackEditModelInternal;
        const Row* pTrack = findTrack( track );
        const bool bSpan  = 0.0f < length && length <= 1.0f;
        if ( pTrack == nullptr || bSpan == false )
            return nullopt;
        const float32 from = Internal::roundAt( MathUtil::clamp( at, 0.0f, 1.0f - length ) );
        const float32 to   = Internal::roundAt( from + length );
        if ( addElement( pTrack->_element, XMLFields::getFieldAttributeName( &KartTrackDef::_listSurfaceZone ),
                         { makeNumber( XMLFields::getFieldAttributeName( &KartSurfaceZoneDef::_from ), from ), makeNumber( XMLFields::getFieldAttributeName( &KartSurfaceZoneDef::_to ), to ) } ) == false )
            return nullopt;
        // 행을 다시 지었다 — 새 구간은 트랙의 마지막 `<Surface>` 이고 행도 문서 순서다
        const Row* pRebuilt = findTrack( track );
        if ( pRebuilt == nullptr || pRebuilt->_listSurface.empty() )
            return nullopt;
        return static_cast<uint32>( pRebuilt->_listSurface.size() ) - 1;
    }

    bool KartTrackEditModel::removeSurface( uint32 track, uint32 surface )
    {
        const Row* pTrack = findTrack( track );
        return pTrack != nullptr && surface < pTrack->_listSurface.size() && removeElement( pTrack->_listSurface[surface]._element );
    }

    bool KartTrackEditModel::moveSurfaceEdge( uint32 track, uint32 surface, EditorTimelineDragTarget target, float32 deltaAt, float32 minLength )
    {
        using Internal    = KartTrackEditModelInternal;
        const Row* pTrack = findTrack( track );
        if ( pTrack == nullptr || surface >= pTrack->_listSurface.size() )
            return false;
        const Row::SurfaceRow& row  = pTrack->_listSurface[surface];
        float32                from = row._from;
        float32                to   = row._to;
        dragSpan( from, to, target, deltaAt, 0.0f, 1.0f, minLength );
        // 움직인 끝만 적는 단위에 맞춘다(긴 소수로 적힌 값을 맞추다 반대로 옮기지 않는다)
        if ( from != row._from )
            from = Internal::roundAt( from );
        if ( to != row._to )
            to = Internal::roundAt( to );
        // 바뀐 칸만 적는다(더한 뒤에 단위에 맞춰 긴 소수를 남기지 않는다)
        vector<CatalogXMLNewAttribute> listAttribute;
        if ( from != row._from )
            listAttribute.push_back( makeNumber( XMLFields::getFieldAttributeName( &KartSurfaceZoneDef::_from ), from ) );
        if ( to != row._to )
            listAttribute.push_back( makeNumber( XMLFields::getFieldAttributeName( &KartSurfaceZoneDef::_to ), to ) );
        return listAttribute.empty() == false && setAttributes( row._element, listAttribute );
    }
} // namespace sw::editor
