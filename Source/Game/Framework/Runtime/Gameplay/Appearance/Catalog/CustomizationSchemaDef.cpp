#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CustomizationSchemaDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearancePartDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CharacterAppearanceCatalog.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /**
     * @brief 매개변수 원소(`<Slider>` · `<Color>` · `<Choice>` · `<Attachment>`)가 모두 받는 칸입니다.
     * @details `default` 는 종류마다 꼴이 달라(수 · 색 · 선택지 이름) 파생 구조체가 저마다 갖는다. 받지 않는 칸은 칸 읽기가 오류로 낸다(언리얼의 기반 USTRUCT 와 파생 USTRUCT, Godot 의 Resource 상속과 같은 자리).
     */
    REFLECT()
    struct CustomizationParamEntryParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY()
        hashed_string _category{};
        PROPERTY()
        hashed_string _symmetry{};
    };

    /** @brief `<Slider>` 의 칸입니다. */
    REFLECT()
    struct CustomizationSliderParams : public CustomizationParamEntryParams
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _min{ 0.0f };
        PROPERTY()
        float32 _max{ 1.0f };
        PROPERTY()
        optional<float32> _default{}; ///< 적지 않으면 범위의 아래 끝
    };

    /** @brief `<Color>` 의 칸입니다. */
    REFLECT()
    struct CustomizationColorParams : public CustomizationParamEntryParams
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _palette{}; ///< 고를 수 있는 견본 묶음(`<Palette id>`). 비어 있으면 자유 색
        PROPERTY()
        float4 _default{ 1.0f, 1.0f, 1.0f, 1.0f };
    };

    /** @brief `<Choice>` 의 칸입니다. */
    REFLECT()
    struct CustomizationChoiceParams : public CustomizationParamEntryParams
    {
        REFLECT_BODY();

        PROPERTY()
        optional<hashed_string> _default{}; ///< 선택지 이름. 적지 않으면 첫 선택지
    };

    /** @brief `<Attachment>` 의 칸입니다. */
    REFLECT()
    struct CustomizationAttachmentParams : public CustomizationChoiceParams
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _socket{};
    };

    /** @brief 선택지(`<Option …/>`)의 칸입니다(파일 스키마 — 회전은 파일 글 그대로 도 단위). */
    REFLECT()
    struct CustomizationOptionParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY()
        hashed_string _visual{};
        PROPERTY()
        hashed_string _variant{};
        PROPERTY()
        hashed_string _materialVariant{};
        PROPERTY()
        hashed_string _voiceSound{};
        /** @brief 소켓에 붙일 프리팹입니다 — 저장 꼴은 GUID 참조(`AssetRefBase`, 같은 이름의 다른 칸과 저장 꼴이 같다). */
        PROPERTY()
        AssetRef<PrefabAsset> _prefab;
        PROPERTY()
        hashed_string _sprite{};
        PROPERTY( Units = m )
        float3 _offset{};
        PROPERTY()
        EulerAngles _rotation{};
    };

    /** @brief 조건(`<Condition parameter options min max/>`)의 칸입니다. 구간은 적지 않으면 대상 슬라이더의 범위다. */
    REFLECT()
    struct CustomizationConditionParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _parameter{};
        PROPERTY()
        optional<float32> _min{};
        PROPERTY()
        optional<float32> _max{};
        PROPERTY( Name = "options" )
        vector<hashed_string> _listChoice{}; ///< 선택지 이름 목록(대상 매개변수의 항목인지는 읽은 뒤 본다)
    };

    /** @brief `<Swatch name color>` 의 칸입니다. */
    REFLECT()
    struct CustomizationSwatchParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY( Required )
        float4 _color{};
    };

    /** @brief `<Palette id>` 의 칸입니다. */
    REFLECT()
    struct CustomizationPaletteParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
    };

    /** @brief `<Migration toVersion>` 의 칸입니다. 빠졌거나 차례가 아닌 판은 읽는 쪽이 한 오류(`Appearance.MigrationOrder`)로 알린다. */
    REFLECT()
    struct CustomizationMigrationParams
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _toVersion{ 0 };
    };

    /** @brief `<Rename from to>` · `<Split from to>` 의 칸입니다. 새 이름의 개수는 단계 종류가 정한다(`Appearance.MigrationTargets`). */
    REFLECT()
    struct CustomizationMigrationMoveParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _from{};
        PROPERTY( Name = "to" )
        vector<hashed_string> _listTo{};
    };

    /** @brief `<Remove parameter>` 의 칸입니다. */
    REFLECT()
    struct CustomizationMigrationRemoveParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _parameter{};
    };

    /** @brief `<PaletteIndexToColor parameter palette>` 의 칸입니다. */
    REFLECT()
    struct CustomizationMigrationPaletteParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _parameter{};
        PROPERTY( Required )
        hashed_string _palette{};
    };

    bool CustomizationDriveDef::isDrivenSection( const AppearanceSectionDef& section ) const
    {
        if ( _type == CustomizationDriveType::DyeChannel && section._bDyeable == false )
            return false;
        const auto matches = [&section]( const hashed_string& tag )
        { return section.matchesTag( tag ); };
        const bool bIncluded = _listInclude.empty() || ContainerUtil::containsIf( _listInclude, matches );
        return bIncluded && ContainerUtil::containsIf( _listExclude, matches ) == false;
    }

    namespace
    {
        struct CustomizationSchemaDefInternal
        {
            /** @brief 드라이브 종류 하나가 받는 값과 건드리는 것입니다. 종류마다 한 줄이고, 값을 거는 일은 `ResolvedAppearance` 의 갈래다. */
            struct DriveTypeRow
            {
                CustomizationValueType _valueType; ///< 이 드라이브를 몰 수 있는 매개변수 값의 꼴
                bool                   _bMaterial; ///< 머티리얼에 건다 — 주인(`owner`)과 구간(`include` · `exclude`)을 적을 수 있다
            };

            static const DriveTypeRow& getDriveTypeRow( CustomizationDriveType type )
            {
                static constexpr auto kArrRow = EnumArray<CustomizationDriveType, DriveTypeRow>::makeKeyed( {
                    {         CustomizationDriveType::Morph, { CustomizationValueType::Number, false }},
                    {CustomizationDriveType::BoneProportion, { CustomizationValueType::Number, false }},
                    {CustomizationDriveType::MaterialScalar,  { CustomizationValueType::Number, true }},
                    { CustomizationDriveType::MaterialColor,   { CustomizationValueType::Color, true }},
                    {    CustomizationDriveType::DyeChannel,   { CustomizationValueType::Color, true }},
                    {   CustomizationDriveType::PaletteSwap,  { CustomizationValueType::Color, false }},
                } );
                return kArrRow[type];
            }

            static constexpr int32 kColorBits = 8; ///< 공유 코드 · 세이브의 색 채널 하나

            // ---------------------------------------------------------------- 매개변수 원소의 칸
            /** @brief 매개변수 원소의 칸을 칸 구조체 @p TParams 로 읽어 공통 칸을 @p outParam 에 옮깁니다. 오류는 보고서에 쌓인다. */
            template <typename TParams>
            static TParams readEntry( const XMLNode& node, CustomizationParamDef& outParam, ValidationContext& context, const XMLSourceText& source )
            {
                const TParams params = GameDataXML::readDef<TParams>( node, source, context )._value;
                outParam._name       = params._name;
                outParam._category   = params._category;
                outParam._symmetry   = params._symmetry;
                return params;
            }

            static void takeDefaultOption( const XMLNode& node, const CustomizationChoiceParams& params, CustomizationParamDef& outParam, ValidationContext& context, const XMLSourceText& source )
            {
                outParam._defaultOption = params._default.value_or( hashed_string{} ); // 적지 않으면 readParameter 가 첫 선택지로 채운다
                if ( params._default.has_value() && params._default->empty() )
                    (void)source.addErrorFormat( context, "Appearance.DefaultNotAnOption", node, "<%#> '%#' default names no option", node.getName(), params._name.c_str() );
            }

            static void readSliderParams( const XMLNode& node, CustomizationParamDef& outParam, ValidationContext& context, const XMLSourceText& source )
            {
                const CustomizationSliderParams params = readEntry<CustomizationSliderParams>( node, outParam, context, source );
                outParam._min                          = params._min;
                outParam._max                          = params._max;
                outParam._default                      = params._default.value_or( params._min );
                // 범위 밖 기본값은 자르지 않고 오류다.
                const bool bInRange = params._min <= outParam._default && outParam._default <= params._max;
                if ( params._default.has_value() && bInRange == false )
                    (void)source.addErrorFormat( context, "Appearance.SliderRange", node, "<Slider> '%#' default %# is outside [%#, %#]", params._name.c_str(), outParam._default, params._min, params._max );
            }

            static void readColorParams( const XMLNode& node, CustomizationParamDef& outParam, ValidationContext& context, const XMLSourceText& source )
            {
                const CustomizationColorParams params = readEntry<CustomizationColorParams>( node, outParam, context, source );
                outParam._palette                     = params._palette; // 견본은 카탈로그가 스키마를 다 읽은 뒤 채운다(`load`)
                outParam._defaultColor                = params._default;
            }

            static void readChoiceParams( const XMLNode& node, CustomizationParamDef& outParam, ValidationContext& context, const XMLSourceText& source )
            {
                const CustomizationChoiceParams params = readEntry<CustomizationChoiceParams>( node, outParam, context, source );
                takeDefaultOption( node, params, outParam, context, source );
            }

            static void readAttachmentParams( const XMLNode& node, CustomizationParamDef& outParam, ValidationContext& context, const XMLSourceText& source )
            {
                const CustomizationAttachmentParams params = readEntry<CustomizationAttachmentParams>( node, outParam, context, source );
                takeDefaultOption( node, params, outParam, context, source );
                outParam._socket = params._socket; // 부착 매개변수만 필수라 readParameter 가 확인한다
            }

            // ---------------------------------------------------------------- 값 꼴: 수
            static void writeNumber( BitWriter& writer, const CustomizationValue& value ) { writer.writeFloat( value._number._x ); }
            static bool readNumberValue( BitReader& reader, const CustomizationParamDef*, CustomizationValue& outValue )
            {
                outValue._number._x = reader.readFiniteFloat();
                return reader.hasFailed() == false;
            }
            static void makeDefaultNumber( const CustomizationParamDef& param, CustomizationValue& outValue ) { outValue._number = float4( param._default, 0.0f, 0.0f, 0.0f ); }
            static void snapNumber( const CustomizationParamDef& param, CustomizationValue& inoutValue )
            {
                inoutValue._number = float4( param.dequantizeSlider( param.quantizeSlider( inoutValue._number._x ) ), 0.0f, 0.0f, 0.0f );
            }
            static void pickNumber( const CharacterAppearanceValueDef& value, uint32 seed, CustomizationValueSet& inoutValues )
            {
                inoutValues.setNumber( value._parameter, value._min + ( value._max - value._min ) * CharacterAppearanceCatalog::pickUnit( seed, value._parameter.getHash() ) );
            }
            static void storeNumber( const CustomizationValue& value, CharacterAppearanceValueDef& outValueDef )
            {
                outValueDef._bHasNumber = SW_TRUE;
                outValueDef._min        = value._number._x;
                outValueDef._max        = value._number._x;
            }
            static bool hasPresetNumber( const CharacterAppearanceValueDef& value ) { return value._bHasNumber == SW_TRUE; }

            // ---------------------------------------------------------------- 값 꼴: 색
            static void writeColor( BitWriter& writer, const CustomizationValue& value )
            {
                CustomizationParamDef::writeColorChannel( writer, value._number._x );
                CustomizationParamDef::writeColorChannel( writer, value._number._y );
                CustomizationParamDef::writeColorChannel( writer, value._number._z );
                CustomizationParamDef::writeColorChannel( writer, value._number._w );
            }
            static bool readColorValue( BitReader& reader, const CustomizationParamDef*, CustomizationValue& outValue )
            {
                outValue._number._x = CustomizationParamDef::readColorChannel( reader );
                outValue._number._y = CustomizationParamDef::readColorChannel( reader );
                outValue._number._z = CustomizationParamDef::readColorChannel( reader );
                outValue._number._w = CustomizationParamDef::readColorChannel( reader );
                return reader.hasFailed() == false;
            }
            static void makeDefaultColor( const CustomizationParamDef& param, CustomizationValue& outValue ) { outValue._number = param._defaultColor; }
            static void snapColor( const CustomizationParamDef& param, CustomizationValue& inoutValue )
            {
                inoutValue._number = CustomizationParamDef::snapToSwatch( param._listSwatch, inoutValue._number ); // 견본 묶음이 있으면 가장 가까운 견본(공유 코드로 온 임의 색도 팔레트로 돌아온다)
                inoutValue._number = unorm8x4::fromFloat4( inoutValue._number ).toFloat4();                        // 공유 코드의 색 격자(`unorm8::fromFloat`)와 같다
            }
            static void pickColor( const CharacterAppearanceValueDef& value, uint32 seed, CustomizationValueSet& inoutValues )
            {
                if ( value._listColor.empty() == false )
                {
                    inoutValues.setColor( value._parameter,
                                          value._listColor[CharacterAppearanceCatalog::pickIndex( seed, value._parameter.getHash(), static_cast<uint32>( value._listColor.size() ) )] );
                }
            }
            static void storeColor( const CustomizationValue& value, CharacterAppearanceValueDef& outValueDef ) { outValueDef._listColor.push_back( value._number ); }
            static bool hasPresetColor( const CharacterAppearanceValueDef& value ) { return value._listColor.empty() == false; }

            // ---------------------------------------------------------------- 값 꼴: 항목 이름
            static void writeOption( BitWriter& writer, const CustomizationValue& value ) { writer.writeUint32( CustomizationSchemaDef::toSavedHash( value._option ) ); }
            static bool readOptionValue( BitReader& reader, const CustomizationParamDef* pParam, CustomizationValue& outValue )
            {
                const uint32 optionHash = reader.readUint32();
                outValue._option        = pParam != nullptr ? CustomizationSchemaDef::findByHash<&CustomizationParamDef::OptionDef::_name>( optionHash, pParam->_listChoice )
                                                            : CustomizationSchemaDef::makeHashPlaceholder( optionHash );
                return reader.hasFailed() == false;
            }
            static void makeDefaultOption( const CustomizationParamDef& param, CustomizationValue& outValue ) { outValue._option = param._defaultOption; }
            static void snapOption( const CustomizationParamDef&, CustomizationValue& ) {} // 항목 이름은 격자가 없다
            static void pickOption( const CharacterAppearanceValueDef& value, uint32 seed, CustomizationValueSet& inoutValues )
            {
                if ( value._listChoice.empty() == false )
                {
                    inoutValues.setOption( value._parameter,
                                           value._listChoice[CharacterAppearanceCatalog::pickIndex( seed, value._parameter.getHash(), static_cast<uint32>( value._listChoice.size() ) )] );
                }
            }
            static void storeOption( const CustomizationValue& value, CharacterAppearanceValueDef& outValueDef ) { outValueDef._listChoice.push_back( value._option ); }
            static bool hasPresetOption( const CharacterAppearanceValueDef& value ) { return value._listChoice.empty() == false; }

            static void readDrive( const XMLNode& node, CustomizationParamDef& inoutParam, ValidationContext& context, const XMLSourceText& source, const hashed_string& schemaID )
            {
                // 구간을 적지 않으면 매개변수의 범위다(이 데이터의 값). 깨진 값 · 모르는 종류 · 채널 0..2 밖은 오류다(PROPERTY 가 본다).
                CustomizationDriveDef drive;
                drive._from = inoutParam._min;
                drive._to   = inoutParam._max;
                if ( GameDataXML::overlayProperties( node, drive, source, context ) == false )
                    return;
                const DriveTypeRow& driveType = getDriveTypeRow( drive._type );
                if ( drive.isSectionTargeted() && driveType._bMaterial == false )
                {
                    context.addError( "Appearance.DriveSectionTargetInvalid", "%#: schema '%#' parameter '%#' drive %# cannot name sections (include/exclude is for material drives)", source._path, schemaID.c_str(),
                                      inoutParam._name.c_str(), EnumNameCache::getEnumName( drive._type ) );
                    return;
                }
                if ( drive._owner.empty() == false && driveType._bMaterial == false )
                {
                    context.addError( "Appearance.DriveOwnerInvalid", "%#: schema '%#' parameter '%#' drive %# cannot name an owner (owner is for material drives)", source._path, schemaID.c_str(),
                                      inoutParam._name.c_str(), EnumNameCache::getEnumName( drive._type ) );
                    return;
                }
                const bool bFits = CustomizationTypeInfo::find( inoutParam._type )._valueType == driveType._valueType;
                if ( bFits == false || drive._target.empty() )
                {
                    context.addError( "Appearance.ParameterCannotDrive", "%#: schema '%#' parameter '%#' cannot drive %# '%#'", source._path, schemaID.c_str(), inoutParam._name.c_str(), EnumNameCache::getEnumName( drive._type ), drive._target.c_str() );
                    return;
                }
                inoutParam._listDrive.push_back( drive );
            }

            static void readOption( const XMLNode& node, CustomizationParamDef& inoutParam, ValidationContext& context, const XMLSourceText& source, const hashed_string& schemaID )
            {
                CustomizationOptionParams        params = GameDataXML::readLeafDef<CustomizationOptionParams>( node, source, context )._value; // 오류는 보고서에 쌓인다
                CustomizationParamDef::OptionDef option;
                option._name               = params._name;
                option._visual             = params._visual;
                option._variant            = params._variant;
                option._materialVariant    = params._materialVariant;
                option._voiceSound         = params._voiceSound;
                const hashed_string prefab = params._prefab.getKey();
                const hashed_string sprite = params._sprite;
                option._asset              = prefab.empty() ? sprite : prefab;
                option._offset             = params._offset;
                option._rotation           = params._rotation;
                const bool bChoiceOnly     = option._visual.empty() == false || option._variant.empty() == false || option._materialVariant.empty() == false || option._voiceSound.empty() == false;
                const bool bNamesAsset     = CustomizationTypeInfo::find( inoutParam._type )._bNamesAsset;
                if ( option._name.empty() || inoutParam.findOption( option._name ) != nullptr )
                    context.addError( "Appearance.OptionNameInvalid", "%#: schema '%#' parameter '%#' has an option without a name ('None' reads as no name) or a duplicate option '%#'", source._path, schemaID.c_str(), inoutParam._name.c_str(), option._name.c_str() );
                else if ( bNamesAsset && bChoiceOnly )
                    context.addError( "Appearance.OptionAssetTypeInvalid", "%#: schema '%#' attachment '%#' option '%#' may only name a prefab or sprite", source._path, schemaID.c_str(), inoutParam._name.c_str(), option._name.c_str() );
                else if ( bNamesAsset == false && option._asset.empty() == false )
                    context.addError( "Appearance.OptionAssetTypeInvalid", "%#: schema '%#' choice '%#' option '%#' cannot name a prefab or sprite", source._path, schemaID.c_str(), inoutParam._name.c_str(), option._name.c_str() );
                else if ( prefab.empty() == false && sprite.empty() == false )
                    context.addError( "Appearance.OptionAssetTypeInvalid", "%#: schema '%#' option '%#' names both a prefab and a sprite", source._path, schemaID.c_str(), option._name.c_str() );
                else
                    inoutParam._listChoice.push_back( option );
            }

            static void readCondition( const XMLNode& node, const CustomizationSchemaDef& schema, CustomizationParamDef& inoutParam, ValidationContext& context, const XMLSourceText& source )
            {
                const CustomizationConditionParams  params = GameDataXML::readLeafDef<CustomizationConditionParams>( node, source, context )._value; // 구간은 대상을 안 뒤에 채운다
                CustomizationParamDef::ConditionDef condition;
                condition._parameter  = params._parameter;
                condition._listChoice = params._listChoice;
                // 조건은 앞에 선언한 매개변수만 가리킬 수 있다. 아직 목록에 들어가지 않은 자기 자신도 가리킬 수 없으므로 순환이 생길 수 없다.
                const CustomizationParamDef* pTarget = schema.findParameter( condition._parameter );
                if ( pTarget == nullptr )
                {
                    context.addError( "Appearance.ConditionNotDeclaredBefore", "%#: schema '%#' parameter '%#' condition must name a parameter declared before it, not '%#'", source._path, schema._id.c_str(), inoutParam._name.c_str(),
                                      condition._parameter.c_str() );
                    return;
                }
                const bool bRangeGiven = params._min.has_value() || params._max.has_value();
                if ( pTarget->_type == CustomizationType::Slider )
                {
                    // 적지 않은 구간 끝은 대상 슬라이더의 범위다. 뒤집힌 구간은 늘 꺼진 매개변수가 되므로 오류다.
                    condition._min = params._min.value_or( pTarget->_min );
                    condition._max = params._max.value_or( pTarget->_max );
                    if ( ( condition._min <= condition._max ) == false )
                    {
                        context.addError( "Appearance.ConditionShape", "%#: schema '%#' parameter '%#' condition on '%#' has min > max", source._path, schema._id.c_str(), inoutParam._name.c_str(), condition._parameter.c_str() );
                        return;
                    }
                }
                else if ( bRangeGiven )
                {
                    // 슬라이더가 아닌 대상에 적은 구간은 쓰이지 않는다. 조용히 버리지 않는다.
                    context.addError( "Appearance.ConditionShape", "%#: schema '%#' parameter '%#' condition on non-slider '%#' cannot have min/max", source._path, schema._id.c_str(), inoutParam._name.c_str(), condition._parameter.c_str() );
                    return;
                }
                else if ( CustomizationParamDef::isOptionType( pTarget->_type ) == false || condition._listChoice.empty() )
                {
                    context.addError( "Appearance.ConditionShape", "%#: schema '%#' parameter '%#' condition on '%#' needs options (choice) or min/max (slider)", source._path, schema._id.c_str(), inoutParam._name.c_str(),
                                      condition._parameter.c_str() );
                    return;
                }
                for ( const hashed_string& option : condition._listChoice )
                {
                    if ( pTarget->findOption( option ) == nullptr )
                    {
                        context.addError( "Appearance.OptionUnknown", "%#: schema '%#' parameter '%#' condition names unknown option '%#' of '%#'", source._path, schema._id.c_str(), inoutParam._name.c_str(), option.c_str(),
                                          condition._parameter.c_str() );
                    }
                }
                inoutParam._listCondition.push_back( condition );
            }

            /** @brief 매개변수 하나의 자식(`<Drive>` · `<Option>` · `<Condition>`)을 읽는 쪽입니다. 오류는 문맥에 남아 로드가 지므로 줄은 늘 true 다. */
            struct ParameterReader
            {
                const CustomizationSchemaDef& _schema;
                CustomizationParamDef&        _param;
                const XMLSourceText&          _source;

                bool readDrive( const XMLNode& node, ValidationContext& context )
                {
                    CustomizationSchemaDefInternal::readDrive( node, _param, context, _source, _schema._id );
                    return true;
                }
                bool readOption( const XMLNode& node, ValidationContext& context )
                {
                    CustomizationSchemaDefInternal::readOption( node, _param, context, _source, _schema._id );
                    return true;
                }
                bool readCondition( const XMLNode& node, ValidationContext& context )
                {
                    CustomizationSchemaDefInternal::readCondition( node, _schema, _param, context, _source );
                    return true;
                }
            };

            static void readParameter( const XMLNode& node, CustomizationType type, CustomizationSchemaDef& inoutSchema, ValidationContext& context, const XMLSourceText& source )
            {
                CustomizationParamDef param;
                param._type = type;
                CustomizationTypeInfo::find( type )._readParams( node, param, context, source );
                if ( param._name.empty() || inoutSchema.findParameter( param._name ) != nullptr )
                {
                    context.addError( "Appearance.ParameterNameInvalid", "%#: schema '%#' has a parameter without a name or a duplicate '%#'", source._path, inoutSchema._id.c_str(), param._name.c_str() );
                    return;
                }
                if ( type == CustomizationType::Slider && ( param._max > param._min ) == false )
                    context.addError( "Appearance.SliderRange", "%#: schema '%#' slider '%#' needs min < max", source._path, inoutSchema._id.c_str(), param._name.c_str() );
                if ( type == CustomizationType::Attachment && param._socket.empty() )
                    context.addError( "Appearance.AttachmentNeedsSocket", "%#: schema '%#' attachment '%#' needs a socket", source._path, inoutSchema._id.c_str(), param._name.c_str() );
                // 고르기 · 부착은 선택지를, 슬라이더 · 색은 드라이브를 받는다.
                using Element                                = XMLCatalogElement<ParameterReader>;
                static constexpr Element kArrOptionElement[] = {
                    Element::of<&ParameterReader::readOption>( "Option" ),
                    Element::of<&ParameterReader::readCondition>( "Condition" ),
                };
                static constexpr Element kArrDriveElement[] = {
                    Element::of<&ParameterReader::readDrive>( "Drive" ),
                    Element::of<&ParameterReader::readCondition>( "Condition" ),
                };
                ParameterReader reader{ inoutSchema, param, source };
                const bool      bOptionType = CustomizationParamDef::isOptionType( type );
                if ( bOptionType )
                    XMLElementReadResult::readChildren( reader, node, context, kArrOptionElement, source ).relayTo( context );
                else
                    XMLElementReadResult::readChildren( reader, node, context, kArrDriveElement, source ).relayTo( context );
                if ( bOptionType )
                {
                    if ( param._listChoice.empty() )
                    {
                        context.addError( "Appearance.ParameterNoOption", "%#: schema '%#' parameter '%#' has no <Option>", source._path, inoutSchema._id.c_str(), param._name.c_str() );
                    }
                    else if ( param._defaultOption.empty() )
                    {
                        param._defaultOption = param._listChoice.front()._name;
                    }
                    else if ( param.findOption( param._defaultOption ) == nullptr )
                    {
                        context.addError( "Appearance.DefaultNotAnOption", "%#: schema '%#' parameter '%#' default '%#' is not one of its options", source._path, inoutSchema._id.c_str(), param._name.c_str(),
                                          param._defaultOption.c_str() );
                    }
                }
                inoutSchema._listParameter.push_back( param );
            }

            /** @brief 견본 묶음의 `<Swatch name color/>` 를 읽는 쪽입니다. */
            struct PaletteReader
            {
                CustomizationSchemaCatalog::Palette& _palette;
                const XMLSourceText&                 _source;

                bool readSwatch( const XMLNode& node, ValidationContext& context )
                {
                    const CustomizationSwatchParams params = GameDataXML::readDef<CustomizationSwatchParams>( node, _source, context )._value;
                    if ( params._name.empty() )
                        return true; // 빠진 이름은 위 읽기가 보고서에 남겼다
                    // 색 목록은 이름 목록과 순서가 같다. 이름을 더했을 때만 색을 더한다.
                    if ( GameDataXML::addUnique<nullptr>( params._name, node, _source, context, _palette._listSwatchName, _palette._id.c_str() ) )
                        _palette._listSwatch.push_back( params._color );
                    return true;
                }
            };

            /** @brief 견본 묶음(`<Palette id><Swatch name color/></Palette>`)을 읽습니다. 견본이 없거나 이름이 겹치면 오류입니다. */
            static void readPalette( const XMLNode& node, GameCatalog<CustomizationSchemaCatalog::Palette>& inoutPaletteCatalog, ValidationContext& context, const XMLSourceText& source )
            {
                CustomizationSchemaCatalog::Palette palette;
                palette._id                            = GameDataXML::readDef<CustomizationPaletteParams>( node, source, context )._value._id;
                using Element                          = XMLCatalogElement<PaletteReader>;
                static constexpr Element kArrElement[] = {
                    Element::of<&PaletteReader::readSwatch>( "Swatch" ),
                };
                PaletteReader reader{ palette, source };
                XMLElementReadResult::readChildren( reader, node, context, kArrElement, source ).relayTo( context );
                if ( palette._id.empty() )
                    return;
                if ( palette._listSwatch.empty() )
                {
                    context.addError( "Appearance.PaletteInvalid", "%#: palette '%#' needs at least one <Swatch>", source._path, palette._id.c_str() );
                    return;
                }
                (void)GameDataXML::addUnique( palette, node, source, context, inoutPaletteCatalog ); // 겹친 id 는 더하지 않고 오류로 남는다
            }

            /** @brief 판 올림 단계 묶음의 단계 원소를 읽는 쪽입니다. 이름 없는 단계는 오류가 남았으므로 더하지 않는다. */
            struct MigrationReader
            {
                const CustomizationSchemaDef&         _schema;
                CustomizationSchemaDef::MigrationDef& _migration;
                const XMLSourceText&                  _source;

                bool readRename( const XMLNode& node, ValidationContext& context ) { return readMove( node, CustomizationMigrationType::Rename, context ); }
                bool readSplit( const XMLNode& node, ValidationContext& context ) { return readMove( node, CustomizationMigrationType::Split, context ); }
                bool readMove( const XMLNode& node, CustomizationMigrationType type, ValidationContext& context )
                {
                    const CustomizationMigrationMoveParams   params = GameDataXML::readDef<CustomizationMigrationMoveParams>( node, _source, context )._value;
                    CustomizationSchemaDef::MigrationDef::Op op;
                    op._type              = type;
                    op._from              = params._from;
                    op._listTo            = params._listTo;
                    const bool bCountFits = type == CustomizationMigrationType::Rename ? op._listTo.size() == 1 : op._listTo.size() >= 2;
                    if ( bCountFits == false || VectorUtil::contains( op._listTo, op._from ) )
                    {
                        context.addError( "Appearance.MigrationTargets", "%#: schema '%#' <%#> from '%#' needs %# new name(s) other than itself in 'to'", _source._path, _schema._id.c_str(), node.getName(),
                                          op._from.c_str(), type == CustomizationMigrationType::Rename ? "one" : "two or more" );
                        return true;
                    }
                    return add( op );
                }
                bool readPaletteIndexToColor( const XMLNode& node, ValidationContext& context )
                {
                    const CustomizationMigrationPaletteParams params = GameDataXML::readDef<CustomizationMigrationPaletteParams>( node, _source, context )._value;
                    CustomizationSchemaDef::MigrationDef::Op  op;
                    op._type    = CustomizationMigrationType::PaletteIndexToColor;
                    op._from    = params._parameter;
                    op._palette = params._palette;
                    return add( op );
                }
                bool readRemove( const XMLNode& node, ValidationContext& context )
                {
                    CustomizationSchemaDef::MigrationDef::Op op;
                    op._type = CustomizationMigrationType::Remove;
                    op._from = GameDataXML::readDef<CustomizationMigrationRemoveParams>( node, _source, context )._value._parameter;
                    return add( op );
                }
                bool add( const CustomizationSchemaDef::MigrationDef::Op& op )
                {
                    if ( op._from.empty() == false )
                        _migration._listOp.push_back( op );
                    return true;
                }
            };

            /**
             * @brief 판 올림 단계 묶음(`<Migration toVersion="n">` — 자식 `Rename` · `Split` · `PaletteIndexToColor` · `Remove`)을 읽습니다.
             * @details 판은 1 부터 빈 판 없이 차례로 적는다(n 은 지금까지 읽은 묶음 수 + 1). 견본 묶음은 카탈로그가 다 읽은 뒤 잇는다(`load`).
             */
            static void readMigration( const XMLNode& node, CustomizationSchemaDef& inoutSchema, ValidationContext& context, const XMLSourceText& source )
            {
                CustomizationSchemaDef::MigrationDef migration;
                const int32                          expectedVersion = static_cast<int32>( inoutSchema._listMigration.size() + CustomizationSchemaDef::MigrationDef::kFirstVersion );
                const int32                          toVersion       = GameDataXML::readDef<CustomizationMigrationParams>( node, source, context )._value._toVersion;
                if ( toVersion != expectedVersion || toVersion > inoutSchema._version )
                {
                    context.addError( "Appearance.MigrationOrder", "%#: schema '%#' <Migration> needs toVersion=%# (steps go 1, 2, ... up to the schema version %# with no gap)", source._path, inoutSchema._id.c_str(),
                                      expectedVersion, inoutSchema._version );
                    return;
                }
                migration._toVersion                   = static_cast<uint32>( toVersion );
                using Element                          = XMLCatalogElement<MigrationReader>;
                static constexpr Element kArrElement[] = {
                    Element::of<&MigrationReader::readRename>( "Rename" ),
                    Element::of<&MigrationReader::readSplit>( "Split" ),
                    Element::of<&MigrationReader::readPaletteIndexToColor>( "PaletteIndexToColor" ),
                    Element::of<&MigrationReader::readRemove>( "Remove" ),
                };
                MigrationReader reader{ inoutSchema, migration, source };
                XMLElementReadResult::readChildren( reader, node, context, kArrElement, source ).relayTo( context );
                inoutSchema._listMigration.push_back( migration );
            }

            /** @brief 단계 하나를 값 목록에 겁니다. 옮길 수 없는 값(견본 번호가 묶음 밖 · 수가 아님)은 그 값만 빼고 @p inoutListDropped 에 이름을 담습니다. */
            static void applyMigrationOp( const CustomizationSchemaDef::MigrationDef::Op& op, vector<CustomizationValue>& inoutListValue, vector<hashed_string>& inoutListDropped )
            {
                const auto isFrom = [&op]( const CustomizationValue& value )
                { return CustomizationSchemaDef::matchesStoredName( value._parameter, op._from ); };
                switch ( op._type )
                {
                    case CustomizationMigrationType::Remove:
                    {
                        (void)VectorUtil::removeIf( inoutListValue, isFrom );
                        return;
                    }
                    case CustomizationMigrationType::Rename:
                    case CustomizationMigrationType::Split:
                    {
                        vector<CustomizationValue> listMoved;
                        for ( const CustomizationValue& value : inoutListValue )
                        {
                            if ( isFrom( value ) )
                                listMoved.push_back( value );
                        }
                        (void)VectorUtil::removeIf( inoutListValue, isFrom );
                        for ( const CustomizationValue& moved : listMoved )
                        {
                            for ( const hashed_string& to : op._listTo )
                            {
                                // 새 이름의 값이 이미 있으면 그것이 뒤에 정한 값이다 — 옛 값으로 덮지 않는다
                                if ( VectorUtil::containsBy<&CustomizationValue::_parameter>( inoutListValue, to ) )
                                    continue;
                                CustomizationValue copied = moved;
                                copied._parameter         = to;
                                inoutListValue.push_back( copied );
                            }
                        }
                        return;
                    }
                    case CustomizationMigrationType::PaletteIndexToColor:
                    {
                        // 묶음 밖 번호 · NaN 은 어느 색인지 모른다 — 가까운 색으로 맞추지 않고 그 값만 뺀다(나머지 값은 읽는다)
                        const auto isOutside = [&op, &isFrom]( const CustomizationValue& value )
                        {
                            const float32 index = value._number._x;
                            return isFrom( value ) && ( ( index >= 0.0f ) == false || index + 0.5f >= static_cast<float32>( op._listSwatch.size() ) );
                        };
                        for ( const CustomizationValue& value : inoutListValue )
                        {
                            if ( isOutside( value ) )
                                inoutListDropped.push_back( op._from );
                        }
                        (void)VectorUtil::removeIf( inoutListValue, isOutside );
                        for ( CustomizationValue& value : inoutListValue )
                        {
                            if ( isFrom( value ) == false )
                                continue;
                            value._parameter = op._from; // 공유 코드의 자리 이름도 지금 이름으로
                            value._option    = hashed_string{};
                            value._number    = op._listSwatch[MathUtil::roundToInt<size_t>( value._number._x )];
                        }
                        return;
                    }
                }
            }

            static constexpr int32 kHashPlaceholderDigits = 8; ///< 32 비트 해시의 16 진 자리 수

            /** @brief 8 비트 격자 번호(`unorm8::fromFloat( 채널 ).getRaw()` 로 쓴 값)를 색 채널로 바꿉니다. 바깥 값이라 격자 끝으로 자른다. */
            static float32 dequantizeColorChannel( uint32 step )
            {
                return unorm8::fromRaw( static_cast<uint8>( MathUtil::min<uint32>( step, unorm8::kMaxRaw ) ) ).toFloat();
            }
        };
    } // namespace

    const CustomizationTypeInfo& CustomizationTypeInfo::find( CustomizationType type )
    {
        using Internal                                                                = CustomizationSchemaDefInternal;
        using Value                                                                   = CustomizationValueType;
        static constexpr EnumArray<CustomizationType, CustomizationTypeInfo> kArrInfo = EnumArray<CustomizationType, CustomizationTypeInfo>::makeKeyed( {
            {    CustomizationType::Slider,    { Value::Number, false, &Internal::readSliderParams }},
            {     CustomizationType::Color,      { Value::Color, false, &Internal::readColorParams }},
            {    CustomizationType::Choice,    { Value::Option, false, &Internal::readChoiceParams }},
            {CustomizationType::Attachment, { Value::Option, true, &Internal::readAttachmentParams }},
        } );
        return kArrInfo[type];
    }

    const CustomizationValueTypeInfo& CustomizationValueTypeInfo::find( CustomizationType type )
    {
        using Internal                                                                          = CustomizationSchemaDefInternal;
        static constexpr EnumArray<CustomizationValueType, CustomizationValueTypeInfo> kArrInfo = EnumArray<CustomizationValueType, CustomizationValueTypeInfo>::makeKeyed( {
            {CustomizationValueType::Number,
             { 1, 1, &Internal::writeNumber, &Internal::readNumberValue, &Internal::makeDefaultNumber, &Internal::snapNumber, &Internal::pickNumber, &Internal::storeNumber, &Internal::hasPresetNumber }},
            { CustomizationValueType::Color,
             { 4, 3, &Internal::writeColor, &Internal::readColorValue, &Internal::makeDefaultColor, &Internal::snapColor, &Internal::pickColor, &Internal::storeColor, &Internal::hasPresetColor }       },
            {CustomizationValueType::Option,
             { 0, 0, &Internal::writeOption, &Internal::readOptionValue, &Internal::makeDefaultOption, &Internal::snapOption, &Internal::pickOption, &Internal::storeOption,
             &Internal::hasPresetOption }                                                                                                                                                                },
        } );
        return kArrInfo[CustomizationTypeInfo::find( type )._valueType];
    }

    void CustomizationParamDef::writeColorChannel( BitWriter& writer, float32 value )
    {
        writer.writeBits( unorm8::fromFloat( value ).getRaw(), CustomizationSchemaDefInternal::kColorBits );
    }

    float32 CustomizationParamDef::readColorChannel( BitReader& reader )
    {
        return CustomizationSchemaDefInternal::dequantizeColorChannel( reader.readBits( CustomizationSchemaDefInternal::kColorBits ) );
    }

    const CustomizationParamDef::OptionDef* CustomizationParamDef::findOption( const hashed_string& option ) const
    {
        return VectorUtil::findBy<&OptionDef::_name>( _listChoice, option );
    }

    CustomizationValue CustomizationParamDef::makeDefaultValue() const
    {
        CustomizationValue value;
        value._parameter = _name;
        CustomizationValueTypeInfo::find( _type )._makeDefault( *this, value );
        return value;
    }

    const CustomizationParamDef* CustomizationSchemaDef::findParameter( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&CustomizationParamDef::_name>( _listParameter, name );
    }

    bool CustomizationSchemaCatalog::load( const XMLNode& root, ValidationContext& context, const XMLSourceText& source )
    {
        clear();
        const size_t errorCountBefore = context.getIssues().size();
        GameDataXML::reportRootAttributes( root, source, context );
        /** 비공개 목록에 더하므로 함수 안의 형식으로 둔다. 견본 묶음과 스키마는 파일 어디에 적어도 된다. */
        struct CatalogReader
        {
            CustomizationSchemaCatalog&     _catalog;
            vector<CustomizationSchemaDef>& _listSchema; ///< 견본을 이은 뒤 카탈로그에 더한다(카탈로그의 정의는 더한 뒤 고치지 않는다)
            const XMLSourceText&            _source;

            bool readPalette( const XMLNode& node, ValidationContext& context )
            {
                CustomizationSchemaDefInternal::readPalette( node, _catalog._paletteCatalog, context, _source );
                return true;
            }
            bool readSchema( const XMLNode& node, ValidationContext& context )
            {
                CustomizationSchemaDef schema = GameDataXML::readDef<CustomizationSchemaDef>( node, _source, context )._value;
                if ( schema._id.empty() )
                    return true; // 빠진 id 는 위 읽기가 보고서에 남겼다
                // 원소 이름이 매개변수 종류라 표로 두지 않는다. 열거에 종류를 더하면 읽기가 따라온다.
                for ( const XMLNode paramNode : node.children() )
                {
                    if ( paramNode.isNamed( "Migration" ) )
                    {
                        CustomizationSchemaDefInternal::readMigration( paramNode, schema, context, _source );
                    }
                    else if ( const optional<CustomizationType> type = EnumNameCache::tryParseEnum<CustomizationType>( paramNode.getName() ) )
                    {
                        CustomizationSchemaDefInternal::readParameter( paramNode, *type, schema, context, _source );
                    }
                    else
                    {
                        StringBuilder<constant::buffer::kMax256> message;
                        message.appendFormat( "<%#> has unknown element <%#>", node.getName(), paramNode.getName() );
                        _source.addError( context, "Xml.UnknownElement", paramNode, message.view() );
                    }
                }
                // 판 n 의 값은 판 n+1 .. 지금 판의 단계를 모두 지나야 한다 — 빠진 판이 있으면 그 판의 세이브를 올릴 수 없다.
                if ( schema._listMigration.size() + CustomizationSchemaDef::MigrationDef::kFirstVersion != static_cast<size_t>( schema._version ) + 1 )
                {
                    context.addError( "Appearance.MigrationMissing", "%#: schema '%#' is version %# but has %# <Migration> step(s) - versions 1..%# each need one", _source._path, schema._id.c_str(), schema._version,
                                      schema._listMigration.size(), schema._version );
                }
                // 공유 코드와 네트워크는 매개변수 이름을 32 비트 해시로 싣는다. 한 스키마 안에서 해시가 겹치면 안 된다.
                for ( size_t lhs = 0; lhs < schema._listParameter.size(); ++lhs )
                {
                    for ( size_t rhs = lhs + 1; rhs < schema._listParameter.size(); ++rhs )
                    {
                        if ( static_cast<uint32>( schema._listParameter[lhs]._name.getHash() ) == static_cast<uint32>( schema._listParameter[rhs]._name.getHash() ) )
                        {
                            context.addError( "Appearance.IDHashClash", "%#: schema '%#' parameters '%#' and '%#' share a 32-bit name hash - rename one", _source._path, schema._id.c_str(),
                                              schema._listParameter[lhs]._name.c_str(), schema._listParameter[rhs]._name.c_str() );
                        }
                    }
                }
                _listSchema.push_back( schema );
                return true;
            }
        };
        using Element                          = XMLCatalogElement<CatalogReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&CatalogReader::readPalette>( "Palette" ),
            Element::of<&CatalogReader::readSchema>( "Schema" ),
        };
        vector<CustomizationSchemaDef> listSchema;
        CatalogReader                  reader{ *this, listSchema, source };
        XMLElementReadResult::readChildren( reader, root, context, kArrElement, source ).relayTo( context );
        // 견본 묶음은 파일 어디에 적어도 된다 — 스키마를 다 읽은 뒤 이름으로 잇는다. 모르는 묶음은 오류다(자유 색으로 조용히 풀지 않는다).
        const auto linkPalette = [this]( const hashed_string& id, vector<float4>& outListSwatch )
        {
            const Palette* pPalette = findPalette( id );
            if ( pPalette != nullptr )
                outListSwatch = pPalette->_listSwatch;
            return pPalette != nullptr;
        };
        for ( CustomizationSchemaDef& schema : listSchema )
        {
            for ( CustomizationSchemaDef::MigrationDef& migration : schema._listMigration )
            {
                for ( CustomizationSchemaDef::MigrationDef::Op& op : migration._listOp )
                {
                    const bool bUnknownPalette = op._type == CustomizationMigrationType::PaletteIndexToColor && linkPalette( op._palette, op._listSwatch ) == false;
                    if ( bUnknownPalette )
                    {
                        context.addError( "Appearance.PaletteUnknown", "%#: schema '%#' migration to version %# names unknown palette '%#'", source._path, schema._id.c_str(), migration._toVersion,
                                          op._palette.c_str() );
                    }
                }
            }
            for ( CustomizationParamDef& param : schema._listParameter )
            {
                // 드라이브의 주인은 같은 스키마의 고르기여야 한다 — 그 고르기가 낸 부품만 그 이름을 주인으로 가진다.
                for ( const CustomizationDriveDef& drive : param._listDrive )
                {
                    if ( drive._owner.empty() )
                        continue;
                    const CustomizationParamDef* pOwner = schema.findParameter( drive._owner );
                    if ( pOwner == nullptr || pOwner->_type != CustomizationType::Choice )
                    {
                        context.addError( "Appearance.DriveOwnerInvalid", "%#: schema '%#' parameter '%#' drive owner '%#' is not a <Choice> of the schema", source._path, schema._id.c_str(),
                                          param._name.c_str(), drive._owner.c_str() );
                    }
                }
                if ( param._palette.empty() == false && linkPalette( param._palette, param._listSwatch ) == false )
                    context.addError( "Appearance.PaletteUnknown", "%#: schema '%#' color '%#' names unknown palette '%#'", source._path, schema._id.c_str(), param._name.c_str(), param._palette.c_str() );
            }
            // 겹친 id 는 더하지 않고 오류로 남는다. 스키마 원소는 여기서 모르므로 줄 없이 경로만 단다.
            (void)GameDataXML::addUnique( schema, root, XMLSourceText{ source._path, {} }, context, _schemaCatalog );
        }
        return context.getIssues().size() == errorCountBefore;
    }

    float4 CustomizationParamDef::snapToSwatch( const vector<float4>& listSwatch, const float4& color )
    {
        if ( listSwatch.empty() )
            return color;
        const float4* pBest    = &listSwatch.front();
        float32       bestDist = MathUtil::kMaxFloat;
        for ( const float4& swatch : listSwatch )
        {
            const float4  delta = swatch - color;
            const float32 dist  = delta._x * delta._x + delta._y * delta._y + delta._z * delta._z + delta._w * delta._w;
            if ( dist < bestDist )
            {
                bestDist = dist;
                pBest    = &swatch;
            }
        }
        return *pBest;
    }

    uint32 CustomizationParamDef::quantizeSlider( float32 value ) const
    {
        const float32 range = _max - _min;
        if ( range <= 0.0f )
            return 0;
        return unorm16::fromFloat( ( value - _min ) / range ).getRaw();
    }

    float32 CustomizationParamDef::dequantizeSlider( uint32 step ) const
    {
        return _min + ( _max - _min ) * unorm16::fromRaw( static_cast<uint16>( MathUtil::min<uint32>( step, unorm16::kMaxRaw ) ) ).toFloat();
    }

    expected<void> CustomizationSchemaDef::normalize( const CustomizationValueSet& values, CustomizationValueSet& outValues, vector<hashed_string>* pOutListDropped ) const
    {
        // 값을 쓰는 입구는 하나다 — 옛 판 값은 여기서 지금 판으로 올린다(해석기 · 편집 창 · 감시 값이 같은 길). 더 새 판이면 기본값만 담고 까닭을 돌려준다.
        CustomizationValueSet upgraded;
        vector<hashed_string> listDropped;
        const expected<void>  result = migrate( values, upgraded, &listDropped );
        if ( pOutListDropped != nullptr )
            pOutListDropped->insert( pOutListDropped->end(), listDropped.begin(), listDropped.end() );
        if ( result.has_value() == false )
            upgraded.clear();
        outValues.clear();
        for ( const CustomizationParamDef& param : _listParameter )
        {
            CustomizationValue        value       = param.makeDefaultValue();
            const CustomizationValue* pGiven      = upgraded.findValue( param._name );
            const bool                bOptionType = CustomizationParamDef::isOptionType( param._type );
            if ( pGiven != nullptr && bOptionType == false )
                value._number = pGiven->_number;
            else if ( pGiven != nullptr && param.findOption( pGiven->_option ) != nullptr )
                value._option = pGiven->_option;
            else if ( pGiven != nullptr && pOutListDropped != nullptr )
                pOutListDropped->push_back( pGiven->_option );
            // 기본값도 같은 격자로 맞춘다. 정규화를 두 번 해도 결과가 같아야 하고, 전송한 값과 기본값이 비트까지 같아야 하기 때문이다.
            CustomizationValueTypeInfo::find( param._type )._snap( param, value );
            outValues.setValue( value );
        }
        outValues.setSchemaVersion( getVersion() );
        return result;
    }

    expected<void> CustomizationSchemaDef::migrate( const CustomizationValueSet& values, CustomizationValueSet& outValues, vector<hashed_string>* pOutListDropped ) const
    {
        const uint32 current = getVersion();
        const uint32 stored  = values.getSchemaVersion().value_or( current ); // 판을 찍지 않은 값은 지금 판의 값이다
        if ( stored > current )
            return unexpected( Error{ Error::Type::Unsupported, "customization values are from a newer schema version than this content", _id.view() } );
        vector<CustomizationValue> listValue = values.getValues();
        vector<hashed_string>      listDropped;
        for ( uint32 version = stored + 1; version <= current; ++version )
        {
            const size_t stepIndex = static_cast<size_t>( version - MigrationDef::kFirstVersion );
            if ( stepIndex >= _listMigration.size() )
                return unexpected( Error{ Error::Type::NotFound, "the schema has no migration step to this version", _id.view() } ); // 읽기가 이미 오류로 알린 스키마
            for ( const MigrationDef::Op& op : _listMigration[stepIndex]._listOp )
            {
                CustomizationSchemaDefInternal::applyMigrationOp( op, listValue, listDropped );
            }
        }
        // 단계를 다 지나고도 이 판에 없는 이름은 뜻이 없다 — 그 값만 뺀다(쿠킹 검사가 단계 없는 제거 · 이름 바꾸기를 막으므로 정상 콘텐츠에서는 생기지 않는다)
        outValues.clear();
        for ( const CustomizationValue& value : listValue )
        {
            if ( findParameter( value._parameter ) != nullptr )
                outValues.setValue( value );
            else
                listDropped.push_back( value._parameter );
        }
        if ( pOutListDropped != nullptr )
            pOutListDropped->insert( pOutListDropped->end(), listDropped.begin(), listDropped.end() );
        outValues.setSchemaVersion( current );
        return {};
    }

    bool CustomizationSchemaDef::matchesStoredName( const hashed_string& stored, const hashed_string& name )
    {
        if ( stored == name )
            return true;
        // 옛 판의 이름은 지금 스키마가 몰라 공유 코드에서 자리 이름으로 온다
        const string_view text = stored.view();
        return name.empty() == false && text.empty() == false && text[0] == '#' && stored == makeHashPlaceholder( static_cast<uint32>( name.getHash() ) );
    }

    hashed_string CustomizationSchemaDef::makeHashPlaceholder( uint32 hash )
    {
        if ( hash == 0 )
            return hashed_string{};
        utf8               arrBuffer[constant::buffer::kMax16];
        const FormatResult result = formatstring( arrBuffer, constant::buffer::kMax16, "#%08x", hash );
        return hashed_string( string_view( arrBuffer, result.getLength() ) );
    }

    uint32 CustomizationSchemaDef::toSavedHash( const hashed_string& name )
    {
        const string_view text         = name.view();
        uint64            hash         = 0;
        const bool        bPlaceholder = static_cast<int32>( text.size() ) == 1 + CustomizationSchemaDefInternal::kHashPlaceholderDigits && text[0] == '#' && CharUtil::tryParseHexFixed( text.substr( 1 ), hash );
        if ( bPlaceholder )
            return static_cast<uint32>( hash );
        return name.empty() ? 0u : static_cast<uint32>( name.getHash() );
    }

    bool CustomizationParamDef::isActive( const CustomizationSchemaDef& schema, const CustomizationValueSet& normalizedValues ) const
    {
        for ( const ConditionDef& condition : _listCondition )
        {
            const CustomizationParamDef* pTarget = schema.findParameter( condition._parameter );
            const CustomizationValue*    pValue  = normalizedValues.findValue( condition._parameter );
            if ( pTarget == nullptr || pValue == nullptr )
                return false;
            // 조건 대상이 꺼져 있으면 그 값도 없는 것으로 본다. 앞 매개변수부터 차례로 판정하므로 연쇄 조건도 한 번에 끝난다.
            if ( pTarget->isActive( schema, normalizedValues ) == false )
                return false;
            if ( pTarget->_type == CustomizationType::Slider )
            {
                const bool bInRange = condition._min <= pValue->_number._x && pValue->_number._x <= condition._max;
                if ( bInRange == false )
                    return false;
            }
            else if ( VectorUtil::contains( condition._listChoice, pValue->_option ) == false )
            {
                return false;
            }
        }
        return true;
    }

    bool CustomizationSchemaDef::applyValue( const CustomizationValue& value, bool bSymmetric, CustomizationValueSet& inoutValues ) const
    {
        const CustomizationParamDef* pParam = findParameter( value._parameter );
        if ( pParam == nullptr )
            return false;
        CustomizationValueSet upgraded;
        if ( migrate( inoutValues, upgraded ).has_value() == false )
            return false;
        inoutValues = std::move( upgraded );
        inoutValues.setValue( value );
        if ( bSymmetric == false || pParam->_symmetry.empty() )
            return true;
        for ( const CustomizationParamDef& partner : _listParameter )
        {
            const bool bNotMirrorPartner = partner._symmetry != pParam->_symmetry || partner._name == pParam->_name || partner._type != pParam->_type;
            if ( bNotMirrorPartner )
                continue;
            CustomizationValue mirrored = value;
            mirrored._parameter         = partner._name;
            inoutValues.setValue( mirrored );
        }
        return true;
    }

    float32 CustomizationParamDef::computeDriveValue( const CustomizationDriveDef& drive, float32 value ) const
    {
        const float32 range = _max - _min;
        const float32 unit  = range > 0.0f ? MathUtil::saturate( ( value - _min ) / range ) : 0.0f;
        return drive._from + ( drive._to - drive._from ) * unit;
    }
} // namespace sw

#include "CustomizationSchemaDef.cpp.gen.inl"
