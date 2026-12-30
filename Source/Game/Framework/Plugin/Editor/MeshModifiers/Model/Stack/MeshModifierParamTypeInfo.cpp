#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierParamTypeInfo.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        struct MeshModifierParamTypeInfoInternal
        {
            // ---------------------------------------------------------------- 수 하나
            static float32 conformFloat( const MeshModifierParamRange& range, float32 value ) { return MathUtil::clamp( value, range._min, range._max ); }
            static float32 conformInt( const MeshModifierParamRange& range, float32 value ) { return MathUtil::clamp( MathUtil::floor( value + 0.5f ), range._min, range._max ); }
            static float32 conformBool( const MeshModifierParamRange&, float32 value ) { return value != 0.0f ? 1.0f : 0.0f; }
            static float32 conformAxis( const MeshModifierParamRange&, float32 value ) { return MathUtil::clamp( MathUtil::floor( value + 0.5f ), 0.0f, 2.0f ); }

            static void conformScalar( const MeshModifierParamDef& def, const MeshModifierParamValue& source, MeshModifierParamValue& inoutTarget )
            {
                if ( MathUtil::isFinite( source._value._x ) )
                    inoutTarget._value._x = MeshModifierParamTypeInfo::find( def._type )._conformScalar( def._range, source._value._x );
            }
            static void writeScalar( const MeshModifierParamValue& value, const JSONValue& target ) { target.setFloat( static_cast<float64>( value._value._x ) ); }
            static bool readScalar( const JSONValue& source, MeshModifierParamValue& outValue )
            {
                const optional<bool>    flag   = source.isBool() ? source.read<bool>() : nullopt;
                const optional<float32> number = source.isNumber() ? source.read<float32>() : nullopt;
                if ( flag.has_value() == false && number.has_value() == false )
                    return false;
                outValue._value._x = flag.has_value() ? ( *flag ? 1.0f : 0.0f ) : *number;
                return true;
            }
            static void packScalar( const MeshModifierParamDef&, const MeshModifierParamValue& value, vector<float4>& outListValue )
            {
                outListValue.push_back( float4{ value._value._x, 0.0f, 0.0f, 0.0f } );
            }

            // ---------------------------------------------------------------- Vector3
            static void conformVector3( const MeshModifierParamDef& def, const MeshModifierParamValue& source, MeshModifierParamValue& inoutTarget )
            {
                const float3& value = source._value;
                if ( value.isFinite() == false )
                    return;
                inoutTarget._value = float3{ MathUtil::clamp( value._x, def._range._min, def._range._max ), MathUtil::clamp( value._y, def._range._min, def._range._max ),
                                             MathUtil::clamp( value._z, def._range._min, def._range._max ) };
            }
            static void writeVector3( const MeshModifierParamValue& value, const JSONValue& target )
            {
                target.setArray();
                target.appendFloat3( value._value );
            }
            static bool readVector3( const JSONValue& source, MeshModifierParamValue& outValue ) { return source.size() == 3 && source.readFloat3( 0, outValue._value ); }
            static void packVector3( const MeshModifierParamDef&, const MeshModifierParamValue& value, vector<float4>& outListValue )
            {
                outListValue.push_back( float4{ value._value._x, value._value._y, value._value._z, 0.0f } );
            }

            // ---------------------------------------------------------------- 곡선
            /**
             * @brief 곡선을 매개변수 규칙으로 다듬어 @p outCurve 에 넣습니다: 유한하지 않은 키는 버리고, 시간은 [0,1] 로 자르고, 접선이 유한하지 않으면 0 으로 하고,
             *        시간 순으로 정렬한 뒤 자동 접선 키의 접선을 다시 센다.
             */
            static void sanitizeCurve( const FloatCurve& source, FloatCurve& outCurve )
            {
                FloatCurve result{};
                result._listKey.reserve( source._listKey.size() );
                for ( const FloatCurveKey& sourceKey : source._listKey )
                {
                    if ( MathUtil::isFinite( sourceKey._time ) == false || MathUtil::isFinite( sourceKey._value ) == false )
                        continue;
                    FloatCurveKey key = sourceKey;
                    key._time         = MathUtil::saturate( key._time );
                    if ( MathUtil::isFinite( key._arriveTangent ) == false )
                        key._arriveTangent = 0.0f;
                    if ( MathUtil::isFinite( key._leaveTangent ) == false )
                        key._leaveTangent = 0.0f;
                    result._listKey.push_back( key );
                }
                result.sortAndComputeAutoTangents();
                outCurve = std::move( result );
            }

            /**
             * @brief 곡선 키 하나를 배열로 씁니다. 선형 키는 [시간, 값](옛 문서와 같다), 상수 · 자동 접선 큐빅은 [시간, 값, 보간],
             *        이징 키는 [시간, 값, 보간, `BlendCurve` 이름], 접선을 손으로 둔 큐빅은 [시간, 값, 보간, 들어오는 접선, 나가는 접선]입니다.
             */
            static void writeCurveKey( const JSONValue& array, const FloatCurveKey& key )
            {
                const JSONValue pair = array.appendElement();
                pair.setArray();
                pair.appendElement().setFloat( static_cast<float64>( key._time ) );
                pair.appendElement().setFloat( static_cast<float64>( key._value ) );
                if ( key._interpolation == CurveInterpolation::Linear )
                    return;
                pair.appendElement().setUint( static_cast<uint64>( key._interpolation ) );
                if ( key._interpolation == CurveInterpolation::Eased )
                    pair.appendElement().setString( EnumNameCache::getEnumName( key._easing ) );
                if ( key._interpolation == CurveInterpolation::Cubic && key._bAutoTangent == false )
                {
                    pair.appendElement().setFloat( static_cast<float64>( key._arriveTangent ) );
                    pair.appendElement().setFloat( static_cast<float64>( key._leaveTangent ) );
                }
            }

            static void writeCurveArray( const JSONValue& array, const FloatCurve& curve )
            {
                array.setArray();
                for ( const FloatCurveKey& key : curve._listKey )
                {
                    writeCurveKey( array, key );
                }
            }

            /**
             * @brief `writeCurveKey` 의 배열을 읽습니다. 선형이 아닌 키의 자동 접선은 `setParamValue` 의 다듬기가 다시 센다.
             * @return 배열이 아니거나 모양이 틀린 키(칸 수 · 숫자가 아닌 칸 · 모르는 보간 · 모르는 이징)가 있으면 false 입니다. 그 키만 버리지 않는다(곡선 모양이 말없이 바뀐다).
             */
            [[nodiscard]] static bool readCurveArray( const JSONValue& source, FloatCurve& outCurve )
            {
                if ( source.isArray() == false )
                    return false;
                outCurve._listKey.clear();
                for ( size_t index = 0; index < source.size(); ++index )
                {
                    const JSONValue pair     = source.at( index );
                    const bool      bKeyPair = pair.isArray() && 2 <= pair.size() && pair.size() <= 5;
                    if ( bKeyPair == false )
                        return false;
                    const optional<float32> time          = pair.at( 0 ).read<float32>();
                    const optional<float32> value         = pair.at( 1 ).read<float32>();
                    const optional<uint32>  interpolation = pair.size() >= 3 ? pair.at( 2 ).read<uint32>() : optional<uint32>{ 0u };
                    const optional<float32> arrive        = pair.size() == 5 ? pair.at( 3 ).read<float32>() : optional<float32>{ 0.0f };
                    const optional<float32> leave         = pair.size() == 5 ? pair.at( 4 ).read<float32>() : optional<float32>{ 0.0f };
                    const bool              bRead         = time.has_value() && value.has_value() && interpolation.has_value() && arrive.has_value() && leave.has_value();
                    if ( bRead == false || *interpolation >= static_cast<uint32>( CurveInterpolation::Count ) )
                        return false;
                    FloatCurveKey key{};
                    key._time          = *time;
                    key._value         = *value;
                    key._interpolation = pair.size() >= 3 ? static_cast<CurveInterpolation>( *interpolation ) : CurveInterpolation::Linear;
                    key._bAutoTangent  = pair.size() == 3 || pair.size() == 4;
                    const bool bEased  = key._interpolation == CurveInterpolation::Eased;
                    if ( bEased != ( pair.size() == 4 ) ) // 이징 이름은 이징 키만, 이징 키는 늘 든다
                        return false;
                    if ( bEased )
                    {
                        const optional<BlendCurve> easing = pair.at( 3 ).isString() ? EnumNameCache::tryParseEnum<BlendCurve>( pair.at( 3 ).asString() ) : nullopt;
                        if ( easing.has_value() == false )
                            return false;
                        key._easing = *easing;
                    }
                    if ( pair.size() == 5 )
                    {
                        key._arriveTangent = *arrive;
                        key._leaveTangent  = *leave;
                    }
                    outCurve._listKey.push_back( key );
                }
                return true;
            }

            static void conformCurve( const MeshModifierParamDef&, const MeshModifierParamValue& source, MeshModifierParamValue& inoutTarget )
            {
                sanitizeCurve( source._curve, inoutTarget._curve );
            }
            static void writeCurve( const MeshModifierParamValue& value, const JSONValue& target ) { writeCurveArray( target, value._curve ); }
            static bool readCurve( const JSONValue& source, MeshModifierParamValue& outValue ) { return readCurveArray( source, outValue._curve ); }
            static void packCurve( const MeshModifierParamDef&, const MeshModifierParamValue& value, vector<float4>& outListValue )
            {
                float32 arrSample[MeshModifier::kGPUCurveSampleCount];
                for ( uint32 sample = 0; sample < MeshModifier::kGPUCurveSampleCount; ++sample )
                {
                    const optional<float32> evaluated = value._curve.evaluate( static_cast<float32>( sample ) / static_cast<float32>( MeshModifier::kGPUCurveSampleCount - 1 ) );
                    arrSample[sample]                 = evaluated.has_value() ? *evaluated : 0.0f; // `MeshModifier::evaluateCurve` 와 같다
                }
                MeshModifier::packFloats( arrSample, MeshModifier::kGPUCurveSampleCount, outListValue );
            }

            // ---------------------------------------------------------------- 곡선 목록
            static constexpr string_view kCurveIDKey   = "id";
            static constexpr string_view kCurveKeysKey = "keys";

            /** @brief 곡선마다 다듬고 id 를 1 ~ 항목 수 상한에서 겹치지 않게 둡니다. 이미 든 id 는 먼저 온 항목이 지키고, 나머지(새 항목 · 복제)는 안 쓰는 가장 작은 번호를 받습니다. */
            static void conformCurveList( const MeshModifierParamDef& def, const MeshModifierParamValue& source, MeshModifierParamValue& inoutTarget )
            {
                const size_t limit = def.getListLimit();
                const size_t count = MathUtil::min( source._listCurve.size(), limit );
                inoutTarget._listCurve.clear();
                inoutTarget._listCurve.resize( count );
                vector<uint8> listUsedID( limit + 1, SW_FALSE ); // 자리 = id
                for ( size_t index = 0; index < count; ++index )
                {
                    const MeshModifierCurveItem& sourceItem = source._listCurve[index];
                    MeshModifierCurveItem&       item       = inoutTarget._listCurve[index];
                    sanitizeCurve( sourceItem._curve, item._curve );
                    const bool bInRange = 0 < sourceItem._id && sourceItem._id <= limit;
                    if ( bInRange == false || listUsedID[sourceItem._id] != SW_FALSE )
                        continue;
                    item._id             = sourceItem._id;
                    listUsedID[item._id] = SW_TRUE;
                }
                uint32 nextID = 1;
                for ( MeshModifierCurveItem& item : inoutTarget._listCurve )
                {
                    if ( item._id != 0 )
                        continue;
                    while ( listUsedID[nextID] != SW_FALSE ) // 항목 수가 상한 이하라 빈 번호가 늘 있다
                    {
                        ++nextID;
                    }
                    item._id = nextID++;
                }
            }
            static void writeCurveList( const MeshModifierParamValue& value, const JSONValue& target )
            {
                target.setArray();
                for ( const MeshModifierCurveItem& item : value._listCurve )
                {
                    const JSONValue object = target.appendElement();
                    object.setObject();
                    object.set( kCurveIDKey ).setUint( item._id );
                    writeCurveArray( object.set( kCurveKeysKey ), item._curve );
                }
            }
            /** @return 항목의 id 가 없거나 0 이거나 겹치면 false 입니다. 번호를 새로 주면 그 id 를 든 값이 다른 곡선을 가리킨다. */
            static bool readCurveList( const JSONValue& source, MeshModifierParamValue& outValue )
            {
                if ( source.isArray() == false )
                    return false;
                for ( size_t index = 0; index < source.size(); ++index )
                {
                    const JSONValue        object = source.at( index );
                    const optional<uint32> id     = object.isObject() ? object.get( kCurveIDKey ).read<uint32>() : nullopt;
                    const bool             bNewID = id.has_value() && *id != 0 && MeshModifierCurveItem::findCurve( outValue._listCurve, *id ) == nullptr;
                    if ( bNewID == false )
                        return false;
                    MeshModifierCurveItem item{};
                    item._id = *id;
                    if ( readCurveArray( object.get( kCurveKeysKey ), item._curve ) == false )
                        return false;
                    outValue._listCurve.push_back( std::move( item ) );
                }
                return true;
            }

            // ---------------------------------------------------------------- 수 목록
            static void conformNumberList( const MeshModifierParamDef& def, const MeshModifierParamValue& source, MeshModifierParamValue& inoutTarget )
            {
                const size_t stride = def.getSafeStride();
                const size_t count  = ( source._listNumber.size() / stride ) * stride;
                inoutTarget._listNumber.clear();
                inoutTarget._listNumber.reserve( count );
                for ( size_t index = 0; index < count; ++index )
                {
                    const float32 value = source._listNumber[index];
                    inoutTarget._listNumber.push_back( MathUtil::isFinite( value ) ? MathUtil::clamp( value, def._range._min, def._range._max ) : 0.0f );
                }
            }
            static void writeNumberList( const MeshModifierParamValue& value, const JSONValue& target )
            {
                target.setArray();
                for ( const float32 number : value._listNumber )
                {
                    target.appendElement().setFloat( static_cast<float64>( number ) );
                }
            }
            static bool readNumberList( const JSONValue& source, MeshModifierParamValue& outValue )
            {
                if ( source.isArray() == false )
                    return false;
                outValue._listNumber.reserve( source.size() );
                for ( size_t index = 0; index < source.size(); ++index )
                {
                    const optional<float32> number = source.at( index ).read<float32>();
                    if ( number.has_value() == false )
                        return false;
                    outValue._listNumber.push_back( *number );
                }
                return true;
            }
            // 모양: float4(항목 수, 항목 원소 수) 뒤에 원소를 float4 하나에 넷씩 평탄하게(셰이더 `ModifierContext::listValue`). 항목 수는 안전 stride(`getSafeStride`)로 나눈 몫(남는 원소는 CPU 와 같이 버린다).
            static void packNumberList( const MeshModifierParamDef& def, const MeshModifierParamValue& value, vector<float4>& outListValue )
            {
                const uint32 stride    = def.getSafeStride();
                const size_t itemCount = value._listNumber.size() / stride;
                outListValue.push_back( float4{ static_cast<float32>( itemCount ), static_cast<float32>( stride ), 0.0f, 0.0f } );
                MeshModifier::packFloats( value._listNumber.data(), itemCount * stride, outListValue );
            }

            // ---------------------------------------------------------------- 글 · 글 목록
            static void conformText( const MeshModifierParamDef&, const MeshModifierParamValue& source, MeshModifierParamValue& inoutTarget ) { inoutTarget._text = source._text; }
            static void writeText( const MeshModifierParamValue& value, const JSONValue& target ) { target.setString( value._text ); }
            static bool readText( const JSONValue& source, MeshModifierParamValue& outValue )
            {
                if ( source.isString() == false )
                    return false;
                outValue._text = string( source.asString() );
                return true;
            }
            static void conformTextList( const MeshModifierParamDef& def, const MeshModifierParamValue& source, MeshModifierParamValue& inoutTarget )
            {
                const size_t count = MathUtil::min( source._listText.size(), def.getListLimit() );
                inoutTarget._listText.clear();
                for ( size_t index = 0; index < count; ++index )
                {
                    inoutTarget._listText.push_back( source._listText[index] );
                }
            }
            static void writeTextList( const MeshModifierParamValue& value, const JSONValue& target )
            {
                target.setArray();
                for ( const string& text : value._listText )
                {
                    target.appendElement().setString( text );
                }
            }
            static bool readTextList( const JSONValue& source, MeshModifierParamValue& outValue )
            {
                if ( source.isArray() == false )
                    return false;
                for ( size_t index = 0; index < source.size(); ++index )
                {
                    const JSONValue item = source.at( index );
                    if ( item.isString() == false )
                        return false;
                    outValue._listText.push_back( string( item.asString() ) );
                }
                return true;
            }
        };
    } // namespace

    const MeshModifierParamTypeInfo& MeshModifierParamTypeInfo::find( MeshModifierParamType type )
    {
        using Internal                                                                        = MeshModifierParamTypeInfoInternal;
        using Storage                                                                         = MeshModifierStorageType;
        static constexpr EnumArray<MeshModifierParamType, MeshModifierParamTypeInfo> kArrInfo = EnumArray<MeshModifierParamType, MeshModifierParamTypeInfo>::makeKeyed( {
            {        MeshModifierParamType::Float, { Storage::Scalar, &Internal::conformFloat }},
            {          MeshModifierParamType::Int,   { Storage::Scalar, &Internal::conformInt }},
            {         MeshModifierParamType::Bool,  { Storage::Scalar, &Internal::conformBool }},
            {         MeshModifierParamType::Axis,  { Storage::Scalar, &Internal::conformAxis }},
            {      MeshModifierParamType::Vector3,                { Storage::Vector3, nullptr }},
            {        MeshModifierParamType::Curve,                  { Storage::Curve, nullptr }},
            {    MeshModifierParamType::Reference,                   { Storage::Text, nullptr }},
            {    MeshModifierParamType::AssetPath,                   { Storage::Text, nullptr }},
            {   MeshModifierParamType::NumberList,             { Storage::NumberList, nullptr }},
            {    MeshModifierParamType::CurveList,              { Storage::CurveList, nullptr }},
            {MeshModifierParamType::ReferenceList,               { Storage::TextList, nullptr }},
        } );
        return kArrInfo[type];
    }

    const MeshModifierStorageInfo& MeshModifierStorageInfo::find( MeshModifierParamType type )
    {
        using Internal                                                                        = MeshModifierParamTypeInfoInternal;
        static constexpr EnumArray<MeshModifierStorageType, MeshModifierStorageInfo> kArrInfo = EnumArray<MeshModifierStorageType, MeshModifierStorageInfo>::makeKeyed( {
            {    MeshModifierStorageType::Scalar,                { false, &Internal::conformScalar, &Internal::writeScalar, &Internal::readScalar, &Internal::packScalar }},
            {   MeshModifierStorageType::Vector3,            { false, &Internal::conformVector3, &Internal::writeVector3, &Internal::readVector3, &Internal::packVector3 }},
            {     MeshModifierStorageType::Curve,                    { false, &Internal::conformCurve, &Internal::writeCurve, &Internal::readCurve, &Internal::packCurve }},
            { MeshModifierStorageType::CurveList,                     { false, &Internal::conformCurveList, &Internal::writeCurveList, &Internal::readCurveList, nullptr }},
            {MeshModifierStorageType::NumberList, { true, &Internal::conformNumberList, &Internal::writeNumberList, &Internal::readNumberList, &Internal::packNumberList }},
            {      MeshModifierStorageType::Text,                                    { false, &Internal::conformText, &Internal::writeText, &Internal::readText, nullptr }},
            {  MeshModifierStorageType::TextList,                        { false, &Internal::conformTextList, &Internal::writeTextList, &Internal::readTextList, nullptr }},
        } );
        return kArrInfo[MeshModifierParamTypeInfo::find( type )._storageType];
    }
} // namespace sw::editor
