/**
 * @file MeshModifierStack.cpp
 * @brief 모디파이어 스택의 순서 편집 · 적용 · 저장 문서 읽기와 쓰기를 구현합니다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierStack.h"

#include "Core/Base/Macros.h"
#include "Core/Base/ReadResult.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/JSON/JSONFields.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierParamUtil.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief 스택 문서(`modifiers.json`)의 머리입니다. 모디파이어 배열(`modifiers`)은 칸마다 `type` 이 고른 클래스가 읽어 주인이 문서째 읽는다(`MeshModifierStackInternal::isModifierListKey`). */
    REFLECT()
    struct MeshModifierStackParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        uint32 _version{ 0 };
        PROPERTY()
        bool _bRecomputeNormals{ false };
    };

    /**
     * @brief 스택 문서의 모디파이어 한 칸에서 공통 키(종류 · 이름 · 켬 · 기준 공간 · 기즈모)를 읽는 리플렉션 구조체입니다(`JSONFields`).
     * @details 종류를 읽어 모디파이어를 만든 뒤 그 값 위에 겹쳐 읽는다. 적지 않은 칸은 만든 모디파이어의 지금 값을 둔다(`JSONFields::overlayProperties`).
     *          매개변수(`params`) · 추가 상태(`extra`)는 키 이름과 값 모양을 고른 종류의 매개변수 표(`MeshModifierParamDef`)와 클래스(`readExtraJSON`)가 실행 중에 정해
     *          주인이 문서째 읽는다(`MeshModifierStackInternal::isOwnerReadEntryKey`). 에디터가 고쳐 쓰는 문서라 JSON 도우미로 읽고 쓴다.
     */
    REFLECT()
    struct MeshModifierEntryParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _type{};
        PROPERTY()
        string _name{};
        PROPERTY()
        string _spaceReference{};
        PROPERTY()
        float3 _center{ 0.0f, 0.0f, 0.0f };
        PROPERTY()
        float3 _rotation{ 0.0f, 0.0f, 0.0f }; ///< X → Y → Z 순서의 오일러 각(도)
        PROPERTY( Max = 2 )
        uint32 _axis{ 1 }; ///< 주축 성분 번호(0 = X, 1 = Y, 2 = Z)
        PROPERTY()
        uint8 _bEnabled : 1;
        PROPERTY()
        uint8                  _bWorldSpace : 1;
        [[maybe_unused]] uint8 _reserved    : 6;

        MeshModifierEntryParams()
            : _bEnabled{ SW_TRUE }
            , _bWorldSpace{ SW_FALSE }
            , _reserved{ 0 }
        {
        }
    };

    namespace
    {
        struct MeshModifierStackInternal
        {
            static constexpr string_view kMeshExtension = ".mesh";
            // 주인이 문서째 읽고 쓰는 키입니다(칸 읽기는 이 이름을 넘긴다). 읽기 · 쓰기 · 넘기기가 이 상수 하나를 쓴다.
            static constexpr string_view kModifiersKey = "modifiers";
            static constexpr string_view kParamsKey    = "params";
            static constexpr string_view kExtraKey     = "extra";

            /** @brief 스택 문서 머리에서 주인이 읽는 키(모디파이어 배열)이면 true 입니다(`JSONFields` 의 다른 읽기 술어). */
            static bool isModifierListKey( const utf8* pName ) { return hashed_string::matchesWrittenName( pName, kModifiersKey ); }
            /** @brief 모디파이어 한 칸에서 주인이 읽는 키(매개변수 · 추가 상태)이면 true 입니다. */
            static bool isOwnerReadEntryKey( const utf8* pName ) { return hashed_string::matchesWrittenName( pName, kParamsKey ) || hashed_string::matchesWrittenName( pName, kExtraKey ); }

            static void writeVector3( const JSONValue& parent, string_view key, const float3& value )
            {
                const JSONValue array = parent.set( key );
                array.setArray();
                array.appendFloat3( value );
            }

            /**
             * @brief 곡선 키 하나를 배열로 씁니다. 선형 키는 [시간, 값](옛 문서와 같다), 상수 · 자동 접선 큐빅은 [시간, 값, 보간],
             *        접선을 손으로 둔 큐빅은 [시간, 값, 보간, 들어오는 접선, 나가는 접선]입니다.
             */
            static void writeCurveKey( const JSONValue& array, const FloatCurveKey& key )
            {
                const JSONValue pair = array.pushBack();
                pair.setArray();
                pair.pushBack().setFloat( static_cast<float64>( key._time ) );
                pair.pushBack().setFloat( static_cast<float64>( key._value ) );
                if ( key._interpolation == CurveInterpolation::Linear )
                    return;
                pair.pushBack().setUint( static_cast<uint64>( key._interpolation ) );
                if ( key._interpolation == CurveInterpolation::Cubic && key._bAutoTangent == false )
                {
                    pair.pushBack().setFloat( static_cast<float64>( key._arriveTangent ) );
                    pair.pushBack().setFloat( static_cast<float64>( key._leaveTangent ) );
                }
            }

            static void writeCurve( const JSONValue& array, const FloatCurve& curve )
            {
                array.setArray();
                for ( const FloatCurveKey& key : curve._listKey )
                {
                    writeCurveKey( array, key );
                }
            }

            /**
             * @brief `writeCurveKey` 의 배열을 읽습니다. 선형이 아닌 키의 자동 접선은 `setParamValue` 의 다듬기가 다시 센다.
             * @return 모양이 틀린 키(칸 수 · 숫자가 아닌 칸 · 모르는 보간)가 있으면 false 입니다. 그 키만 버리지 않는다(곡선 모양이 말없이 바뀐다).
             */
            [[nodiscard]] static bool readCurve( const JSONValue& source, FloatCurve& outCurve )
            {
                outCurve._listKey.clear();
                for ( size_t index = 0; index < source.size(); ++index )
                {
                    const JSONValue pair     = source.at( index );
                    const bool      bKeyPair = pair.isArray() && ( pair.size() == 2 || pair.size() == 3 || pair.size() == 5 );
                    if ( bKeyPair == false )
                        return false;
                    const optional<float32> time          = pair.at( 0 ).read<float32>();
                    const optional<float32> value         = pair.at( 1 ).read<float32>();
                    const optional<uint32>  interpolation = pair.size() >= 3 ? pair.at( 2 ).read<uint32>() : optional<uint32>{ 0u };
                    const optional<float32> arrive        = pair.size() == 5 ? pair.at( 3 ).read<float32>() : optional<float32>{ 0.0f };
                    const optional<float32> leave         = pair.size() == 5 ? pair.at( 4 ).read<float32>() : optional<float32>{ 0.0f };
                    const bool              bRead         = time.has_value() && value.has_value() && interpolation.has_value() && arrive.has_value() && leave.has_value();
                    if ( bRead == false || *interpolation > static_cast<uint32>( CurveInterpolation::Cubic ) )
                        return false;
                    FloatCurveKey key{};
                    key._time          = *time;
                    key._value         = *value;
                    key._interpolation = pair.size() >= 3 ? static_cast<CurveInterpolation>( *interpolation ) : CurveInterpolation::Linear;
                    key._bAutoTangent  = pair.size() == 3;
                    if ( pair.size() == 5 )
                    {
                        key._arriveTangent = *arrive;
                        key._leaveTangent  = *leave;
                    }
                    outCurve._listKey.push_back( key );
                }
                return true;
            }

            static void writeParam( const MeshModifier& modifier, uint32 paramIndex, const JSONValue& params )
            {
                const MeshModifierParamDef&   def   = modifier.getParamDefs()[paramIndex];
                const MeshModifierParamValue& value = modifier.getParamValue( paramIndex );
                switch ( def._type )
                {
                    case MeshModifierParamType::Float:
                    case MeshModifierParamType::Int:
                    case MeshModifierParamType::Bool:
                    case MeshModifierParamType::Axis:
                    {
                        params.set( def._pName ).setFloat( static_cast<float64>( value._value._x ) );
                        break;
                    }
                    case MeshModifierParamType::Vector3:
                    {
                        writeVector3( params, def._pName, value._value );
                        break;
                    }
                    case MeshModifierParamType::Curve:
                    {
                        writeCurve( params.set( def._pName ), value._curve );
                        break;
                    }
                    case MeshModifierParamType::CurveList:
                    {
                        const JSONValue array = params.set( def._pName );
                        array.setArray();
                        for ( const FloatCurve& curve : value._listCurve )
                        {
                            writeCurve( array.pushBack(), curve );
                        }
                        break;
                    }
                    case MeshModifierParamType::ReferenceList:
                    {
                        const JSONValue array = params.set( def._pName );
                        array.setArray();
                        for ( const string& text : value._listText )
                        {
                            array.pushBack().setString( text );
                        }
                        break;
                    }
                    case MeshModifierParamType::NumberList:
                    {
                        const JSONValue array = params.set( def._pName );
                        array.setArray();
                        for ( const float32 number : value._listNumber )
                        {
                            array.pushBack().setFloat( static_cast<float64>( number ) );
                        }
                        break;
                    }
                    case MeshModifierParamType::Reference:
                    case MeshModifierParamType::AssetPath:
                    {
                        params.set( def._pName ).setString( value._text );
                        break;
                    }
                }
            }

            /** @brief 매개변수 하나를 읽습니다. 값의 모양이 매개변수 종류와 다르면 false 입니다(그 매개변수를 기본값으로 두지 않는다). */
            [[nodiscard]] static bool readParam( MeshModifier& modifier, uint32 paramIndex, const JSONValue& source )
            {
                const MeshModifierParamDef& def = modifier.getParamDefs()[paramIndex];
                switch ( def._type )
                {
                    case MeshModifierParamType::Float:
                    case MeshModifierParamType::Int:
                    case MeshModifierParamType::Bool:
                    case MeshModifierParamType::Axis:
                    {
                        const optional<bool>    flag   = source.isBool() ? source.read<bool>() : nullopt;
                        const optional<float32> number = source.isNumber() ? source.read<float32>() : nullopt;
                        if ( flag.has_value() == false && number.has_value() == false )
                            return false;
                        modifier.setScalar( paramIndex, flag.has_value() ? ( *flag ? 1.0f : 0.0f ) : *number );
                        return true;
                    }
                    case MeshModifierParamType::Vector3:
                    {
                        float3 value{};
                        if ( source.size() != 3 || source.readFloat3( 0, value ) == false )
                            return false;
                        modifier.setVector3( paramIndex, value );
                        return true;
                    }
                    case MeshModifierParamType::Curve:
                    {
                        MeshModifierParamValue value{};
                        if ( source.isArray() == false || readCurve( source, value._curve ) == false )
                            return false;
                        modifier.setParamValue( paramIndex, value );
                        return true;
                    }
                    case MeshModifierParamType::CurveList:
                    {
                        if ( source.isArray() == false )
                            return false;
                        MeshModifierParamValue value{};
                        value._listCurve.resize( source.size() );
                        for ( size_t index = 0; index < source.size(); ++index )
                        {
                            const JSONValue item = source.at( index );
                            if ( item.isArray() == false || readCurve( item, value._listCurve[index] ) == false )
                                return false;
                        }
                        modifier.setParamValue( paramIndex, value );
                        return true;
                    }
                    case MeshModifierParamType::ReferenceList:
                    {
                        if ( source.isArray() == false )
                            return false;
                        MeshModifierParamValue value{};
                        for ( size_t index = 0; index < source.size(); ++index )
                        {
                            const JSONValue item = source.at( index );
                            if ( item.isString() == false )
                                return false;
                            value._listText.push_back( item.asString() );
                        }
                        modifier.setParamValue( paramIndex, value );
                        return true;
                    }
                    case MeshModifierParamType::NumberList:
                    {
                        if ( source.isArray() == false )
                            return false;
                        vector<float32> listNumber;
                        listNumber.reserve( source.size() );
                        for ( size_t index = 0; index < source.size(); ++index )
                        {
                            const optional<float32> number = source.at( index ).read<float32>();
                            if ( number.has_value() == false )
                                return false;
                            listNumber.push_back( *number );
                        }
                        modifier.setNumberList( paramIndex, listNumber );
                        return true;
                    }
                    case MeshModifierParamType::Reference:
                    case MeshModifierParamType::AssetPath:
                    {
                        if ( source.isString() == false )
                            return false;
                        modifier.setText( paramIndex, source.asString() );
                        return true;
                    }
                }
                return false;
            }

            /** @brief 모디파이어 @p modifier 의 공통 칸을 문서 꼴로 뜹니다. 쓰기와, 적지 않은 칸을 지금 값으로 두는 겹쳐 읽기가 함께 쓴다. */
            [[nodiscard]] static MeshModifierEntryParams makeEntryParams( const MeshModifier& modifier )
            {
                const MeshModifierGizmo& gizmo = modifier.getGizmo();
                MeshModifierEntryParams  entryParams;
                entryParams._type           = modifier.getTypeID();
                entryParams._name           = modifier.getName();
                entryParams._spaceReference = modifier.getSpaceReference();
                entryParams._center         = gizmo._center;
                entryParams._rotation       = gizmo._rotationDegree;
                entryParams._axis           = gizmo._axisIndex;
                entryParams._bEnabled       = modifier.isEnabled() ? SW_TRUE : SW_FALSE;
                entryParams._bWorldSpace    = modifier.isWorldSpace() ? SW_TRUE : SW_FALSE;
                return entryParams;
            }

            [[nodiscard]] static expected<void> writeModifier( const MeshModifier& modifier, const JSONValue& object )
            {
                object.setObject();
                // 읽기가 만든 모디파이어의 값 위에 겹쳐 읽으므로(적지 않은 칸은 종류마다의 초기값이다) 기본값과 같은 칸도 모두 쓴다.
                JSONFields::writeEveryField( object, makeEntryParams( modifier ) );
                const JSONValue params = object.set( kParamsKey );
                params.setObject();
                for ( uint32 paramIndex = 0; paramIndex < modifier.getParamCount(); ++paramIndex )
                {
                    writeParam( modifier, paramIndex, params );
                }
                const JSONValue extra = object.set( kExtraKey );
                extra.setObject();
                return modifier.writeExtraJSON( extra );
            }

            /** @brief 앞의 @p count 개를 배열 @p array 뒤에 씁니다. */
            [[nodiscard]] static expected<void> writeModifiers( const vector<unique_ptr<MeshModifier>>& listModifier, int32 count, const JSONValue& array )
            {
                for ( int32 index = 0; index < count; ++index )
                {
                    const expected<void> written = writeModifier( *listModifier[static_cast<size_t>( index )], array.pushBack() );
                    if ( written.has_value() == false )
                        return unexpected( written.error() );
                }
                return {};
            }

            /**
             * @brief 모디파이어 하나를 읽습니다. 모르는 종류는 경고하고 @p outModifier 가 비고 true 입니다(그 모듈이 빠진 실행).
             * @return 값의 모양이 틀리면(켬 · 끔 · 벡터 · 축 · 매개변수 · 추가 상태) 오류를 남기고 false 입니다. 그 값을 기본값으로 두지 않는다.
             */
            [[nodiscard]] static bool readModifier( const JSONValue& object, unique_ptr<MeshModifier>& outModifier )
            {
                const auto [entryHead, bEntryRead] = JSONFields::readProperties<MeshModifierEntryParams>( object, "mesh modifier", &isOwnerReadEntryKey );
                if ( bEntryRead == false )
                    return false;
                const string& typeID = entryHead._type;
                outModifier          = MeshModifierRegistry::create( typeID );
                if ( outModifier == nullptr )
                {
                    SW_LOG_WARNING_ID( "MeshModifierStack.UnknownMeshModifierType", "Unknown mesh modifier type '%#' is skipped", typeID.c_str() );
                    return true;
                }
                MeshModifier& modifier = *outModifier;
                // 적지 않은 칸은 만든 모디파이어의 초기값이다. 모르는 키 · 틀린 값 · 범위 밖 축은 `JSONFields` 가 키 이름과 함께 알린다.
                MeshModifierGizmo&                       gizmo       = modifier.getGizmo();
                MeshModifierEntryParams                  entryParams = makeEntryParams( modifier );
                StringBuilder<constant::buffer::kMax256> sourceBuilder;
                sourceBuilder.appendFormat( "mesh modifier '%#'", typeID );
                if ( JSONFields::overlayProperties( object, entryParams, sourceBuilder.view(), &isOwnerReadEntryKey ) == false )
                    return false;
                modifier.setName( entryParams._name );
                modifier.setSpaceReference( entryParams._spaceReference );
                modifier.setEnabled( entryParams._bEnabled != SW_FALSE );
                modifier.setWorldSpace( entryParams._bWorldSpace != SW_FALSE );
                gizmo._center         = entryParams._center;
                gizmo._rotationDegree = entryParams._rotation;
                gizmo._axisIndex      = entryParams._axis;

                const JSONValue params = object.get( kParamsKey );
                if ( params.isObject() )
                {
                    for ( uint32 paramIndex = 0; paramIndex < modifier.getParamCount(); ++paramIndex )
                    {
                        const utf8* pName = modifier.getParamDefs()[paramIndex]._pName;
                        if ( params.has( pName ) && readParam( modifier, paramIndex, params.get( pName ) ) == false )
                        {
                            SW_LOG_ERROR_ID( "MeshModifierStack.MeshModifierParameterDoes", "Mesh modifier '%#' parameter '%#' does not have the shape of its kind: %#", typeID.c_str(), pName, params.get( pName ).describe() );
                            return false;
                        }
                    }
                }
                modifier.onParamsChanged();
                const JSONValue extra = object.get( kExtraKey );
                if ( extra.isObject() && modifier.readExtraJSON( extra ) == false )
                {
                    SW_LOG_ERROR_ID( "MeshModifierStack.MeshModifierBrokenExtra", "Mesh modifier '%#' has broken extra state", typeID.c_str() );
                    return false;
                }
                return true;
            }

            static string_view stripMeshExtension( string_view meshPath )
            {
                return StringUtil::endsWith( meshPath, kMeshExtension ) ? meshPath.substr( 0, meshPath.size() - kMeshExtension.size() ) : meshPath;
            }
        };
    } // namespace

    MeshModifierStack::MeshModifierStack()
        : _listModifier{}
        , _bRecomputeNormals{ SW_FALSE }
    {
    }

    expected<int32> MeshModifierStack::addModifier( string_view typeID )
    {
        unique_ptr<MeshModifier> modifier = MeshModifierRegistry::create( typeID );
        if ( modifier == nullptr )
            return unexpected( Error{ ErrorType::NotFound, "unknown mesh modifier id", typeID } );
        return addModifier( std::move( modifier ) );
    }

    expected<int32> MeshModifierStack::addModifier( unique_ptr<MeshModifier> modifier )
    {
        if ( modifier == nullptr )
            return unexpected( Error{ ErrorType::InvalidArgument, "the mesh modifier is null" } );
        _listModifier.push_back( std::move( modifier ) );
        return static_cast<int32>( _listModifier.size() - 1 );
    }

    bool MeshModifierStack::removeModifier( int32 index )
    {
        return index >= 0 && MeshModifierParamUtil::removeItem( _listModifier, static_cast<size_t>( index ) );
    }

    bool MeshModifierStack::moveUp( int32 index )
    {
        return index >= 0 && MeshModifierParamUtil::moveItemUp( _listModifier, static_cast<size_t>( index ) );
    }

    bool MeshModifierStack::moveDown( int32 index )
    {
        return index >= 0 && MeshModifierParamUtil::moveItemDown( _listModifier, static_cast<size_t>( index ) );
    }

    void MeshModifierStack::clear()
    {
        _listModifier.clear();
    }

    void MeshModifierStack::apply( MeshModifierMesh& inoutMesh, const MeshModifierEvaluation& evaluation ) const
    {
        // 원본 위치가 필요한 모디파이어가 있을 때만 스택 입력을 복사해 넘긴다(바깥 스택이 이미 넘겼으면 그것을 쓴다)
        vector<float3>         listStackInputPosition;
        MeshModifierEvaluation stackEvaluation = evaluation;
        if ( needsStackInputPosition() && stackEvaluation._pListStackInputPosition == nullptr )
        {
            listStackInputPosition                   = inoutMesh._listPosition;
            stackEvaluation._pListStackInputPosition = &listStackInputPosition;
        }
        applyRange( inoutMesh, stackEvaluation, 0, getModifierCount() );
        finishApply( inoutMesh );
    }

    void MeshModifierStack::applyRange( MeshModifierMesh& inoutMesh, const MeshModifierEvaluation& evaluation, int32 firstIndex, int32 endIndex ) const
    {
        const int32 first = MathUtil::max( firstIndex, 0 );
        const int32 end   = MathUtil::min( endIndex, getModifierCount() );
        for ( int32 index = first; index < end; ++index )
        {
            _listModifier[static_cast<size_t>( index )]->apply( inoutMesh, evaluation );
        }
    }

    bool MeshModifierStack::needsStackInputPosition() const
    {
        for ( const unique_ptr<MeshModifier>& modifier : _listModifier )
        {
            if ( modifier->isEnabled() && modifier->needsOriginalPosition() )
                return true;
        }
        return false;
    }

    void MeshModifierStack::finishApply( MeshModifierMesh& inoutMesh ) const
    {
        if ( _bRecomputeNormals )
            MeshModifier::computeFaceNormals( inoutMesh._listPosition, inoutMesh._listNormal );
    }

    expected<string> MeshModifierStack::makeJSONText( int32 indent ) const
    {
        JSONDocument            document;
        const JSONValue         root = document.makeObject();
        MeshModifierStackParams head{};
        head._version           = kVersion;
        head._bRecomputeNormals = _bRecomputeNormals != SW_FALSE;
        JSONFields::writeEveryField( root, head );
        const JSONValue modifiers = root.set( MeshModifierStackInternal::kModifiersKey );
        modifiers.setArray();
        const expected<void> written = MeshModifierStackInternal::writeModifiers( _listModifier, getModifierCount(), modifiers );
        if ( written.has_value() == false )
            return unexpected( written.error() );
        return document.dump( indent );
    }

    expected<string> MeshModifierStack::makePrefixJSONText( int32 endIndex ) const
    {
        JSONDocument         document;
        const JSONValue      modifiers = document.makeArray();
        const expected<void> written   = MeshModifierStackInternal::writeModifiers( _listModifier, MathUtil::min( endIndex, getModifierCount() ), modifiers );
        if ( written.has_value() == false )
            return unexpected( written.error() );
        return document.dump( JSONValue::kCompactIndent );
    }

    bool MeshModifierStack::readJSONText( string_view jsonText )
    {
        // 새 스택에 읽고 다 읽었을 때만 옮긴다 — 진 되돌리기 · 저장본 되돌리기가 쓰던 스택을 지우지 않는다.
        return StagedRead::into( *this, [jsonText]( MeshModifierStack& staged )
        {
            JSONDocument document;
            if ( document.parse( jsonText, "modifiers.json" ) == false )
                return false;
            const JSONValue root         = document.getRoot();
            const auto [head, bHeadRead] = JSONFields::readProperties<MeshModifierStackParams>( root, "modifiers.json", &MeshModifierStackInternal::isModifierListKey );
            const JSONValue modifiers    = root.get( MeshModifierStackInternal::kModifiersKey );
            const bool      bValidHead   = bHeadRead && head._version == kVersion && modifiers.isArray();
            if ( bValidHead == false )
                return false;
            staged._bRecomputeNormals = head._bRecomputeNormals ? SW_TRUE : SW_FALSE;
            for ( size_t index = 0; index < modifiers.size(); ++index )
            {
                const JSONValue          object = modifiers.at( index );
                unique_ptr<MeshModifier> modifier;
                if ( object.isObject() == false || MeshModifierStackInternal::readModifier( object, modifier ) == false )
                    return false;
                if ( modifier != nullptr )                             // 모르는 종류는 readModifier 가 경고하고 건너뛰었다
                    (void)staged.addModifier( std::move( modifier ) ); // 넘긴 것이 nullptr 이 아니므로 번호는 늘 유효하다
            }
            return true;
        } );
    }

    bool MeshModifierStack::saveToFile( const AbsolutePath& absPath ) const
    {
        const expected<string> text = makeJSONText( 2 );
        if ( text.has_value() == false )
        {
            SW_LOG_ERROR_ID( "MeshModifierStack.NotWritable", "Mesh modifier stack could not be written as JSON: %# - %# was not written", text.error(),
                             absPath.str() );
            return false;
        }
        return FileUtil::writeFile( absPath, reinterpret_cast<const uint8*>( text->data() ), text->size() ).has_value();
    }

    bool MeshModifierStack::loadFromFile( const DiskPath& absolutePath )
    {
        string text;
        if ( FileUtil::readTextFile( absolutePath, text ).has_value() == false )
            return false;
        return readJSONText( text );
    }

    string MeshModifierStack::makeSidecarPath( string_view meshPath )
    {
        string path( MeshModifierStackInternal::stripMeshExtension( meshPath ) );
        path.append( kSidecarExtension );
        return path;
    }

    string MeshModifierStack::makeBakedMeshPath( string_view meshPath )
    {
        string path( MeshModifierStackInternal::stripMeshExtension( meshPath ) );
        path.append( kBakedSuffix );
        path.append( MeshModifierStackInternal::kMeshExtension );
        return path;
    }

    MeshModifier* MeshModifierStack::findModifier( int32 index )
    {
        if ( index < 0 || getModifierCount() <= index )
            return nullptr;
        return _listModifier[static_cast<size_t>( index )].get();
    }

    const MeshModifier* MeshModifierStack::findModifier( int32 index ) const
    {
        if ( index < 0 || getModifierCount() <= index )
            return nullptr;
        return _listModifier[static_cast<size_t>( index )].get();
    }
} // namespace sw::editor

#include "MeshModifierStack.cpp.gen.inl"
