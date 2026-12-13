#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/CustomizationSchemaDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"

#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearancePartDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceXMLUtil.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    bool CustomizationDriveDef::isDrivenSection( const AppearanceSectionDef& section ) const
    {
        if ( _kind == CustomizationDriveKind::DyeChannel && section._bDyeable == false )
            return false;
        const auto matches = [&section]( const hashed_string& tag )
        { return section.matchesTag( tag ); };
        const bool bIncluded = _listInclude.empty() || VectorUtil::containsIf( _listInclude, matches );
        return bIncluded && VectorUtil::containsIf( _listExclude, matches ) == false;
    }

    namespace
    {
        struct CustomizationSchemaInternal
        {
            static constexpr const utf8* kArrSwatchAttribute[]           = { "name", "color" };
            static constexpr const utf8* kArrMigrationAttribute[]        = { "toVersion" };
            static constexpr const utf8* kArrMigrationMoveAttribute[]    = { "from", "to" };
            static constexpr const utf8* kArrMigrationParamAttribute[]   = { "parameter" };
            static constexpr const utf8* kArrMigrationPaletteAttribute[] = { "parameter", "palette" };

            static bool isSliderDrive( CustomizationDriveKind kind )
            {
                return kind == CustomizationDriveKind::Morph || kind == CustomizationDriveKind::BoneProportion || kind == CustomizationDriveKind::MaterialScalar;
            }

            /** @brief 매개변수 원소의 칸을 종류 @p kind 의 칸 구조체로 읽어 @p outParam 에 옮깁니다. 그 종류가 받지 않는 칸은 칸 읽기가 오류로 낸다. */
            static void readParameterParams( const XMLNode& node, CustomizationKind kind, CustomizationParamDef& outParam, ValidationContext& context, string_view sourceName )
            {
                // 기본값은 종류마다 꼴이 달라 readParameter 가 손으로 읽는다.
                const auto read = [&]( auto& params )
                {
                    params             = GameDataXML::readDef<std::decay_t<decltype( params )>>( node, XMLSourceText{ sourceName, {} }, context, { "default" } )._value; // 오류는 보고서에 쌓인다
                    outParam._name     = params._name;
                    outParam._category = params._category;
                    outParam._symmetry = params._symmetry;
                };
                switch ( kind )
                {
                    case CustomizationKind::Slider:
                    {
                        CustomizationSliderParams params;
                        read( params );
                        outParam._min = params._min;
                        outParam._max = params._max;
                        return;
                    }
                    case CustomizationKind::Color:
                    {
                        CustomizationColorParams params;
                        read( params );
                        outParam._palette = params._palette; // 견본은 카탈로그가 스키마를 다 읽은 뒤 채운다(`load`)
                        return;
                    }
                    case CustomizationKind::Choice:
                    {
                        CustomizationParamEntryParams params;
                        read( params );
                        return;
                    }
                    case CustomizationKind::Attachment:
                    {
                        CustomizationAttachmentParams params;
                        read( params );
                        outParam._socket = params._socket; // 부착 매개변수만 필수라 readParameter 가 확인한다
                        return;
                    }
                }
            }

            static void readDrive( const XMLNode& node, CustomizationParamDef& inoutParam, ValidationContext& context, string_view sourceName, const hashed_string& schemaID )
            {
                // 구간을 적지 않으면 매개변수의 범위다(이 데이터의 값). 깨진 값 · 모르는 종류 · 채널 0..3 밖은 오류다(PROPERTY 가 본다).
                CustomizationDriveDef drive;
                drive._from = inoutParam._min;
                drive._to   = inoutParam._max;
                if ( GameDataXML::overlayProperties( node, drive, XMLSourceText{ sourceName, {} }, context, { "include", "exclude" } ) == false )
                    return;
                AppearanceXMLUtil::readNameList( node, "include", drive._listInclude, context );
                AppearanceXMLUtil::readNameList( node, "exclude", drive._listExclude, context );
                if ( drive.isSectionTargeted() && drive.isMaterialDrive() == false )
                {
                    context.addError( "Appearance.DriveSectionTargetInvalid", "%#: schema '%#' parameter '%#' drive %# cannot name sections (include/exclude is for material drives)", sourceName, schemaID.c_str(),
                                      inoutParam._name.c_str(), getEnumName( drive._kind ) );
                    return;
                }
                if ( drive._owner.empty() == false && drive.isMaterialDrive() == false )
                {
                    context.addError( "Appearance.DriveOwnerInvalid", "%#: schema '%#' parameter '%#' drive %# cannot name an owner (owner is for material drives)", sourceName, schemaID.c_str(),
                                      inoutParam._name.c_str(), getEnumName( drive._kind ) );
                    return;
                }
                const bool bSliderDrive = isSliderDrive( drive._kind );
                const bool bFits        = ( inoutParam._kind == CustomizationKind::Slider && bSliderDrive ) || ( inoutParam._kind == CustomizationKind::Color && bSliderDrive == false );
                if ( bFits == false || drive._target.empty() )
                {
                    context.addError( "Appearance.ParameterCannotDrive", "%#: schema '%#' parameter '%#' cannot drive %# '%#'", sourceName, schemaID.c_str(), inoutParam._name.c_str(), getEnumName( drive._kind ), drive._target.c_str() );
                    return;
                }
                inoutParam._listDrive.push_back( drive );
            }

            static void readOption( const XMLNode& node, CustomizationParamDef& inoutParam, ValidationContext& context, string_view sourceName, const hashed_string& schemaID )
            {
                CustomizationOptionParams params = GameDataXML::readDef<CustomizationOptionParams>( node, XMLSourceText{ sourceName, {} }, context )._value; // 오류는 보고서에 쌓인다
                CustomizationOptionDef    option;
                option._name               = params._name;
                option._visual             = params._visual;
                option._variant            = params._variant;
                option._materialVariant    = params._materialVariant;
                const hashed_string prefab = params._prefab.key();
                const hashed_string sprite = params._sprite;
                option._asset              = prefab.empty() ? sprite : prefab;
                option._offset             = params._offset;
                option._rotation           = params._rotation;
                const bool bChoiceOnly     = option._visual.empty() == false || option._variant.empty() == false || option._materialVariant.empty() == false;
                if ( option._name.empty() || inoutParam.findOption( option._name ) != nullptr )
                    context.addError( "Appearance.OptionNameInvalid", "%#: schema '%#' parameter '%#' has an option without a name ('None' reads as no name) or a duplicate option '%#'", sourceName, schemaID.c_str(), inoutParam._name.c_str(), option._name.c_str() );
                else if ( inoutParam._kind == CustomizationKind::Attachment && bChoiceOnly )
                    context.addError( "Appearance.OptionAssetKindInvalid", "%#: schema '%#' attachment '%#' option '%#' may only name a prefab or sprite", sourceName, schemaID.c_str(), inoutParam._name.c_str(), option._name.c_str() );
                else if ( inoutParam._kind == CustomizationKind::Choice && option._asset.empty() == false )
                    context.addError( "Appearance.OptionAssetKindInvalid", "%#: schema '%#' choice '%#' option '%#' cannot name a prefab or sprite", sourceName, schemaID.c_str(), inoutParam._name.c_str(), option._name.c_str() );
                else if ( prefab.empty() == false && sprite.empty() == false )
                    context.addError( "Appearance.OptionAssetKindInvalid", "%#: schema '%#' option '%#' names both a prefab and a sprite", sourceName, schemaID.c_str(), option._name.c_str() );
                else
                    inoutParam._listOption.push_back( option );
            }

            static void readCondition( const XMLNode& node, const CustomizationSchemaDef& schema, CustomizationParamDef& inoutParam, ValidationContext& context, string_view sourceName )
            {
                CustomizationConditionDef    condition;
                CustomizationConditionParams params = GameDataXML::readDef<CustomizationConditionParams>( node, XMLSourceText{ sourceName, {} }, context, { "options" } )._value; // 구간은 대상을 안 뒤에 다시 읽는다
                condition._parameter                = params._parameter;
                AppearanceXMLUtil::readNameList( node, "options", condition._listOption, context );
                // 조건은 앞에 선언한 매개변수만 가리킬 수 있다. 아직 목록에 들어가지 않은 자기 자신도 가리킬 수 없으므로 순환이 생길 수 없다.
                const CustomizationParamDef* pTarget = schema.findParameter( condition._parameter );
                if ( pTarget == nullptr )
                {
                    context.addError( "Appearance.ConditionNotDeclaredBefore", "%#: schema '%#' parameter '%#' condition must name a parameter declared before it, not '%#'", sourceName, schema._id.c_str(), inoutParam._name.c_str(),
                                      condition._parameter.c_str() );
                    return;
                }
                const bool bRangeGiven = params._min.has_value() || params._max.has_value();
                if ( pTarget->_kind == CustomizationKind::Slider )
                {
                    // 적지 않은 구간 끝은 대상 슬라이더의 범위다. 뒤집힌 구간은 늘 꺼진 매개변수가 되므로 오류다.
                    condition._min = params._min.value_or( pTarget->_min );
                    condition._max = params._max.value_or( pTarget->_max );
                    if ( ( condition._min <= condition._max ) == false )
                    {
                        context.addError( "Appearance.ConditionShape", "%#: schema '%#' parameter '%#' condition on '%#' has min > max", sourceName, schema._id.c_str(), inoutParam._name.c_str(), condition._parameter.c_str() );
                        return;
                    }
                }
                else if ( bRangeGiven )
                {
                    // 슬라이더가 아닌 대상에 적은 구간은 쓰이지 않는다. 조용히 버리지 않는다.
                    context.addError( "Appearance.ConditionShape", "%#: schema '%#' parameter '%#' condition on non-slider '%#' cannot have min/max", sourceName, schema._id.c_str(), inoutParam._name.c_str(), condition._parameter.c_str() );
                    return;
                }
                else if ( pTarget->_kind == CustomizationKind::Color || condition._listOption.empty() )
                {
                    context.addError( "Appearance.ConditionShape", "%#: schema '%#' parameter '%#' condition on '%#' needs options (choice) or min/max (slider)", sourceName, schema._id.c_str(), inoutParam._name.c_str(),
                                      condition._parameter.c_str() );
                    return;
                }
                for ( const hashed_string& option : condition._listOption )
                {
                    if ( pTarget->findOption( option ) == nullptr )
                    {
                        context.addError( "Appearance.OptionUnknown", "%#: schema '%#' parameter '%#' condition names unknown option '%#' of '%#'", sourceName, schema._id.c_str(), inoutParam._name.c_str(), option.c_str(),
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
                    CustomizationSchemaInternal::readDrive( node, _param, context, _source._path, _schema._id );
                    return true;
                }
                bool readOption( const XMLNode& node, ValidationContext& context )
                {
                    CustomizationSchemaInternal::readOption( node, _param, context, _source._path, _schema._id );
                    return true;
                }
                bool readCondition( const XMLNode& node, ValidationContext& context )
                {
                    CustomizationSchemaInternal::readCondition( node, _schema, _param, context, _source._path );
                    return true;
                }
            };

            static void readParameter( const XMLNode& node, CustomizationKind kind, CustomizationSchemaDef& inoutSchema, ValidationContext& context, const XMLSourceText& source )
            {
                CustomizationParamDef param;
                param._kind = kind;
                readParameterParams( node, kind, param, context, source._path );
                if ( param._name.empty() || inoutSchema.findParameter( param._name ) != nullptr )
                {
                    context.addError( "Appearance.ParameterNameInvalid", "%#: schema '%#' has a parameter without a name or a duplicate '%#'", source._path, inoutSchema._id.c_str(), param._name.c_str() );
                    return;
                }
                if ( kind == CustomizationKind::Slider && ( param._max > param._min ) == false )
                    context.addError( "Appearance.SliderRange", "%#: schema '%#' slider '%#' needs min < max", source._path, inoutSchema._id.c_str(), param._name.c_str() );
                if ( kind == CustomizationKind::Attachment && param._socket.empty() )
                    context.addError( "Appearance.AttachmentNeedsSocket", "%#: schema '%#' attachment '%#' needs a socket", source._path, inoutSchema._id.c_str(), param._name.c_str() );
                // 슬라이더 기본값을 적지 않으면 범위의 아래 끝이다. 범위 밖 기본값은 자르지 않고 오류다.
                param._default = param._min;
                if ( kind == CustomizationKind::Slider )
                    AppearanceXMLUtil::readAttributeInRange( node, "default", Requirement::Optional, param._min, param._max, param._default, context, source._path );
                if ( kind == CustomizationKind::Color )
                    AppearanceXMLUtil::readAttribute( node, "default", Requirement::Optional, param._defaultColor, context, source._path );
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
                if ( kind == CustomizationKind::Choice || kind == CustomizationKind::Attachment )
                    (void)XMLElementReadResult::readChildren( reader, node, context, kArrOptionElement, source );
                else
                    (void)XMLElementReadResult::readChildren( reader, node, context, kArrDriveElement, source );
                if ( kind == CustomizationKind::Choice || kind == CustomizationKind::Attachment )
                {
                    (void)XMLReadUtil::readAttribute( node, "default", Requirement::Optional, context, param._defaultOption ); // 적지 않으면 첫 선택지(오류는 문맥에 남는다)
                    if ( param._listOption.empty() )
                    {
                        context.addError( "Appearance.ParameterNoOption", "%#: schema '%#' parameter '%#' has no <Option>", source._path, inoutSchema._id.c_str(), param._name.c_str() );
                    }
                    else if ( param._defaultOption.empty() )
                    {
                        param._defaultOption = param._listOption.front()._name;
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
                    (void)AppearanceXMLUtil::reportUnknownAttributes( node, kArrSwatchAttribute, context, _source._path );
                    hashed_string name;
                    AppearanceXMLUtil::readAttribute( node, "name", Requirement::Required, name, context, _source._path );
                    float4 color{};
                    AppearanceXMLUtil::readAttribute( node, "color", Requirement::Required, color, context, _source._path );
                    if ( name.empty() )
                        return true; // 빠진 이름은 위 읽기가 보고서에 남겼다
                    // 색 목록은 이름 목록과 순서가 같다. 이름을 더했을 때만 색을 더한다.
                    if ( GameDataXML::addUnique<nullptr>( name, node, _source, context, _palette._listSwatchName, _palette._id.c_str() ) )
                        _palette._listSwatch.push_back( color );
                    return true;
                }
            };

            /** @brief 견본 묶음(`<Palette id><Swatch name color/></Palette>`)을 읽습니다. 견본이 없거나 이름이 겹치면 오류입니다. */
            static void readPalette( const XMLNode& node, GameCatalog<CustomizationSchemaCatalog::Palette>& inoutPaletteCatalog, ValidationContext& context, const XMLSourceText& source )
            {
                CustomizationSchemaCatalog::Palette palette;
                (void)AppearanceXMLUtil::reportUnknownAttributes( node, kArrIDAttribute, context, source._path );
                AppearanceXMLUtil::readAttribute( node, "id", Requirement::Required, palette._id, context, source._path );
                using Element                          = XMLCatalogElement<PaletteReader>;
                static constexpr Element kArrElement[] = {
                    Element::of<&PaletteReader::readSwatch>( "Swatch" ),
                };
                PaletteReader reader{ palette, source };
                (void)XMLElementReadResult::readChildren( reader, node, context, kArrElement, source );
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
                const CustomizationSchemaDef& _schema;
                CustomizationMigrationDef&    _migration;
                const XMLSourceText&          _source;

                bool readRename( const XMLNode& node, ValidationContext& context ) { return readMove( node, CustomizationMigrationKind::Rename, context ); }
                bool readSplit( const XMLNode& node, ValidationContext& context ) { return readMove( node, CustomizationMigrationKind::Split, context ); }
                bool readMove( const XMLNode& node, CustomizationMigrationKind kind, ValidationContext& context )
                {
                    (void)AppearanceXMLUtil::reportUnknownAttributes( node, kArrMigrationMoveAttribute, context, _source._path );
                    CustomizationMigrationOp op;
                    op._kind = kind;
                    AppearanceXMLUtil::readAttribute( node, "from", Requirement::Required, op._from, context, _source._path );
                    AppearanceXMLUtil::readNameList( node, "to", op._listTo, context );
                    const bool bCountFits = kind == CustomizationMigrationKind::Rename ? op._listTo.size() == 1 : op._listTo.size() >= 2;
                    if ( bCountFits == false || VectorUtil::contains( op._listTo, op._from ) )
                    {
                        context.addError( "Appearance.MigrationTargets", "%#: schema '%#' <%#> from '%#' needs %# new name(s) other than itself in 'to'", _source._path, _schema._id.c_str(), node.getName(),
                                          op._from.c_str(), kind == CustomizationMigrationKind::Rename ? "one" : "two or more" );
                        return true;
                    }
                    return add( op );
                }
                bool readPaletteIndexToColor( const XMLNode& node, ValidationContext& context )
                {
                    (void)AppearanceXMLUtil::reportUnknownAttributes( node, kArrMigrationPaletteAttribute, context, _source._path );
                    CustomizationMigrationOp op;
                    op._kind = CustomizationMigrationKind::PaletteIndexToColor;
                    AppearanceXMLUtil::readAttribute( node, "parameter", Requirement::Required, op._from, context, _source._path );
                    AppearanceXMLUtil::readAttribute( node, "palette", Requirement::Required, op._palette, context, _source._path );
                    return add( op );
                }
                bool readRemove( const XMLNode& node, ValidationContext& context )
                {
                    (void)AppearanceXMLUtil::reportUnknownAttributes( node, kArrMigrationParamAttribute, context, _source._path );
                    CustomizationMigrationOp op;
                    op._kind = CustomizationMigrationKind::Remove;
                    AppearanceXMLUtil::readAttribute( node, "parameter", Requirement::Required, op._from, context, _source._path );
                    return add( op );
                }
                bool add( const CustomizationMigrationOp& op )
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
                (void)AppearanceXMLUtil::reportUnknownAttributes( node, kArrMigrationAttribute, context, source._path );
                CustomizationMigrationDef migration;
                const int32               expectedVersion = static_cast<int32>( inoutSchema._listMigration.size() + CustomizationMigrationDef::kFirstVersion );
                int32                     toVersion       = 0;
                AppearanceXMLUtil::readAttributeInRange( node, "toVersion", Requirement::Optional, static_cast<int32>( CustomizationMigrationDef::kFirstVersion ), inoutSchema._version, toVersion, context, source._path );
                if ( toVersion != expectedVersion )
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
                (void)XMLElementReadResult::readChildren( reader, node, context, kArrElement, source );
                inoutSchema._listMigration.push_back( migration );
            }

            /** @brief 단계 하나를 값 목록에 겁니다. 옮길 수 없는 값(견본 번호가 묶음 밖 · 수가 아님)은 그 값만 빼고 @p inoutListDropped 에 이름을 담습니다. */
            static void applyMigrationOp( const CustomizationMigrationOp& op, vector<CustomizationValue>& inoutListValue, vector<hashed_string>& inoutListDropped )
            {
                const auto isFrom = [&op]( const CustomizationValue& value )
                { return CustomizationSchemaDef::matchesStoredName( value._parameter, op._from ); };
                switch ( op._kind )
                {
                    case CustomizationMigrationKind::Remove:
                    {
                        (void)VectorUtil::removeIf( inoutListValue, isFrom );
                        return;
                    }
                    case CustomizationMigrationKind::Rename:
                    case CustomizationMigrationKind::Split:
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
                    case CustomizationMigrationKind::PaletteIndexToColor:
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

            static constexpr const utf8* kArrIDAttribute[]      = { "id" };
            static constexpr int32       kHashPlaceholderDigits = 8; ///< 32 비트 해시의 16 진 자리 수
        };
    } // namespace
} // namespace sw

namespace sw
{
    const CustomizationOptionDef* CustomizationParamDef::findOption( const hashed_string& option ) const
    {
        return VectorUtil::findBy<&CustomizationOptionDef::_name>( _listOption, option );
    }

    CustomizationValue CustomizationParamDef::makeDefaultValue() const
    {
        CustomizationValue value;
        value._parameter = _name;
        switch ( _kind )
        {
            case CustomizationKind::Slider:
            {
                value._number = float4( _default, 0.0f, 0.0f, 0.0f );
                break;
            }
            case CustomizationKind::Color:
            {
                value._number = _defaultColor;
                break;
            }
            case CustomizationKind::Choice:
            case CustomizationKind::Attachment:
            {
                value._option = _defaultOption;
                break;
            }
        }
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
        (void)AppearanceXMLUtil::reportUnknownAttributes( root, nullptr, 0, context, source._path );
        /** 비공개 목록에 더하므로 함수 안의 형식으로 둔다. 견본 묶음과 스키마는 파일 어디에 적어도 된다. */
        struct CatalogReader
        {
            CustomizationSchemaCatalog&     _catalog;
            vector<CustomizationSchemaDef>& _listSchema; ///< 견본을 이은 뒤 카탈로그에 더한다(카탈로그의 정의는 더한 뒤 고치지 않는다)
            const XMLSourceText&            _source;

            bool readPalette( const XMLNode& node, ValidationContext& context )
            {
                CustomizationSchemaInternal::readPalette( node, _catalog._paletteCatalog, context, _source );
                return true;
            }
            bool readSchema( const XMLNode& node, ValidationContext& context )
            {
                CustomizationSchemaDef schema = GameDataXML::readDef<CustomizationSchemaDef>( node, _source, context )._value;
                if ( schema._id.empty() )
                    return true; // 빠진 id 는 위 읽기가 보고서에 남겼다
                // 원소 이름이 매개변수 종류라 표로 두지 않는다. 열거에 종류를 더하면 읽기가 따라온다.
                for ( XMLNode paramNode = node.findChild(); paramNode; paramNode = paramNode.findNextSibling() )
                {
                    if ( paramNode.isNamed( "Migration" ) )
                    {
                        CustomizationSchemaInternal::readMigration( paramNode, schema, context, _source );
                    }
                    else if ( const optional<CustomizationKind> kind = tryParseEnum<CustomizationKind>( paramNode.getName() ) )
                    {
                        CustomizationSchemaInternal::readParameter( paramNode, *kind, schema, context, _source );
                    }
                    else
                    {
                        StringBuilder<constant::buffer::kMax256> message;
                        message.appendFormat( "<%#> has unknown element <%#>", node.getName(), paramNode.getName() );
                        _source.addError( context, "Xml.UnknownElement", paramNode, message.view() );
                    }
                }
                // 판 n 의 값은 판 n+1 .. 지금 판의 단계를 모두 지나야 한다 — 빠진 판이 있으면 그 판의 세이브를 올릴 수 없다.
                if ( schema._listMigration.size() + CustomizationMigrationDef::kFirstVersion != static_cast<size_t>( schema._version ) + 1 )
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
        (void)XMLElementReadResult::readChildren( reader, root, context, kArrElement, source );
        // 견본 묶음은 파일 어디에 적어도 된다 — 스키마를 다 읽은 뒤 이름으로 잇는다. 모르는 묶음은 오류다(자유 색으로 조용히 풀지 않는다).
        for ( CustomizationSchemaDef& schema : listSchema )
        {
            for ( CustomizationMigrationDef& migration : schema._listMigration )
            {
                for ( CustomizationMigrationOp& op : migration._listOp )
                {
                    if ( op._kind != CustomizationMigrationKind::PaletteIndexToColor )
                        continue;
                    const Palette* pPalette = findPalette( op._palette );
                    if ( pPalette == nullptr )
                    {
                        context.addError( "Appearance.PaletteUnknown", "%#: schema '%#' migration to version %# names unknown palette '%#'", source._path, schema._id.c_str(), migration._toVersion,
                                          op._palette.c_str() );
                    }
                    else
                    {
                        op._listSwatch = pPalette->_listSwatch;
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
                    if ( pOwner == nullptr || pOwner->_kind != CustomizationKind::Choice )
                    {
                        context.addError( "Appearance.DriveOwnerInvalid", "%#: schema '%#' parameter '%#' drive owner '%#' is not a <Choice> of the schema", source._path, schema._id.c_str(),
                                          param._name.c_str(), drive._owner.c_str() );
                    }
                }
                if ( param._palette.empty() )
                    continue;
                const Palette* pPalette = findPalette( param._palette );
                if ( pPalette == nullptr )
                {
                    context.addError( "Appearance.PaletteUnknown", "%#: schema '%#' color '%#' names unknown palette '%#'", source._path, schema._id.c_str(), param._name.c_str(), param._palette.c_str() );
                    continue;
                }
                param._listSwatch = pPalette->_listSwatch;
            }
            // 겹친 id 는 더하지 않고 오류로 남는다. 스키마 원소는 여기서 모르므로 줄 없이 경로만 단다.
            (void)GameDataXML::addUnique( schema, root, XMLSourceText{ source._path, {} }, context, _schemaCatalog );
        }
        return context.getIssues().size() == errorCountBefore;
    }

    float4 CustomizationParamDef::snapToSwatch( const float4& color ) const
    {
        if ( _listSwatch.empty() )
            return color;
        const float4* pBest    = &_listSwatch.front();
        float32       bestDist = MathUtil::kMaxFloat;
        for ( const float4& swatch : _listSwatch )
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
        const float32 unit = MathUtil::saturate( ( value - _min ) / range );
        return MathUtil::roundToInt<uint32>( unit * static_cast<float32>( kSliderSteps ) );
    }

    float32 CustomizationParamDef::dequantizeSlider( uint32 step ) const
    {
        const uint32 clamped = MathUtil::min( step, kSliderSteps );
        return _min + ( _max - _min ) * ( static_cast<float32>( clamped ) / static_cast<float32>( kSliderSteps ) );
    }

    uint32 CustomizationParamDef::quantizeColorChannel( float32 value )
    {
        return MathUtil::roundToInt<uint32>( MathUtil::saturate( value ) * static_cast<float32>( kColorSteps ) );
    }

    float32 CustomizationParamDef::dequantizeColorChannel( uint32 step )
    {
        return static_cast<float32>( MathUtil::min( step, kColorSteps ) ) / static_cast<float32>( kColorSteps );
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
            const bool                bOptionKind = param._kind == CustomizationKind::Choice || param._kind == CustomizationKind::Attachment;
            if ( pGiven != nullptr && bOptionKind == false )
                value._number = pGiven->_number;
            else if ( pGiven != nullptr && param.findOption( pGiven->_option ) != nullptr )
                value._option = pGiven->_option;
            else if ( pGiven != nullptr && pOutListDropped != nullptr )
                pOutListDropped->push_back( pGiven->_option );
            // 기본값도 같은 격자로 맞춘다. 정규화를 두 번 해도 결과가 같아야 하고, 전송한 값과 기본값이 비트까지 같아야 하기 때문이다.
            if ( param._kind == CustomizationKind::Slider )
            {
                value._number = float4( param.dequantizeSlider( param.quantizeSlider( value._number._x ) ), 0.0f, 0.0f, 0.0f );
            }
            else if ( param._kind == CustomizationKind::Color )
            {
                value._number = param.snapToSwatch( value._number ); // 견본 묶음이 있으면 가장 가까운 견본(공유 코드로 온 임의 색도 팔레트로 돌아온다)
                value._number = float4( CustomizationParamDef::dequantizeColorChannel( CustomizationParamDef::quantizeColorChannel( value._number._x ) ), CustomizationParamDef::dequantizeColorChannel( CustomizationParamDef::quantizeColorChannel( value._number._y ) ),
                                        CustomizationParamDef::dequantizeColorChannel( CustomizationParamDef::quantizeColorChannel( value._number._z ) ), CustomizationParamDef::dequantizeColorChannel( CustomizationParamDef::quantizeColorChannel( value._number._w ) ) );
            }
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
            return unexpected( Error{ ErrorKind::Unsupported, "customization values are from a newer schema version than this content", _id.view() } );
        vector<CustomizationValue> listValue = values.getValues();
        vector<hashed_string>      listDropped;
        for ( uint32 version = stored + 1; version <= current; ++version )
        {
            const size_t stepIndex = static_cast<size_t>( version - CustomizationMigrationDef::kFirstVersion );
            if ( stepIndex >= _listMigration.size() )
                return unexpected( Error{ ErrorKind::NotFound, "the schema has no migration step to this version", _id.view() } ); // 읽기가 이미 오류로 알린 스키마
            for ( const CustomizationMigrationOp& op : _listMigration[stepIndex]._listOp )
            {
                CustomizationSchemaInternal::applyMigrationOp( op, listValue, listDropped );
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
        const FormatResult result = formatInto( arrBuffer, constant::buffer::kMax16, "#%#", Fmt( hash, Format().hex().width( CustomizationSchemaInternal::kHashPlaceholderDigits ).zeroPad() ) );
        return hashed_string( string_view( arrBuffer, result.getLength() ) );
    }

    uint32 CustomizationSchemaDef::toSavedHash( const hashed_string& name )
    {
        const string_view text         = name.view();
        uint64            hash         = 0;
        const bool        bPlaceholder = static_cast<int32>( text.size() ) == 1 + CustomizationSchemaInternal::kHashPlaceholderDigits && text[0] == '#' && CharUtil::tryParseHexFixed( text.substr( 1 ), hash );
        if ( bPlaceholder )
            return static_cast<uint32>( hash );
        return name.empty() ? 0u : static_cast<uint32>( name.getHash() );
    }

    bool CustomizationParamDef::isActive( const CustomizationSchemaDef& schema, const CustomizationValueSet& normalizedValues ) const
    {
        for ( const CustomizationConditionDef& condition : _listCondition )
        {
            const CustomizationParamDef* pTarget = schema.findParameter( condition._parameter );
            const CustomizationValue*    pValue  = normalizedValues.findValue( condition._parameter );
            if ( pTarget == nullptr || pValue == nullptr )
                return false;
            // 조건 대상이 꺼져 있으면 그 값도 없는 것으로 본다. 앞 매개변수부터 차례로 판정하므로 연쇄 조건도 한 번에 끝난다.
            if ( pTarget->isActive( schema, normalizedValues ) == false )
                return false;
            if ( pTarget->_kind == CustomizationKind::Slider )
            {
                const bool bInRange = condition._min <= pValue->_number._x && pValue->_number._x <= condition._max;
                if ( bInRange == false )
                    return false;
            }
            else if ( VectorUtil::contains( condition._listOption, pValue->_option ) == false )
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
            const bool bNotMirrorPartner = partner._symmetry != pParam->_symmetry || partner._name == pParam->_name || partner._kind != pParam->_kind;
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
