#include "pch.h"

#include "Foundation/Reflection/PropertyEditorMetadata.h"

#include "Core/Log/Logger.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/Registry/RegistrationList.h"

/**
 * @file PropertyEditorMetadata.cpp
 * @brief 에디터 메타데이터의 기본값과 개발 전용 생성 단위가 올리는 줄의 정적 등록 목록입니다.
 */
namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( TypeEditorMetadataSource::getEntries, const TypeEditorMetadataSource, "TypeEditorMetadataRegistry", RegistrationOrder::Insertion )
    SW_DEFINE_REGISTRATION_LIST( EnumEditorMetadataSource::getEntries, const EnumEditorMetadataSource, "EnumEditorMetadataRegistry", RegistrationOrder::Insertion )

    namespace
    {
        struct PropertyEditorMetadataInternal
        {
            /** @brief 커스텀 메타 줄을 넣습니다. 같은 키가 이미 있으면 먼저 적은 값이 남습니다. */
            static void addCustomMeta( unordered_map<hashed_string, string>& outMap, const EditorMetadataRowTable::Row& row )
            {
                outMap.emplace( hashed_string{ row._pKey }, string{ row._pText } );
            }

            /** @brief 그 대상에 없는 칸입니다 — 생성기가 낸 줄과 엔진 메타데이터 구조가 어긋났다. */
            [[noreturn]] static void failUnknownField( const EditorMetadataRowTable::Row& row )
            {
                FatalFormat::reportFatalError( "Editor metadata row of '%#' has field %# that its target %# does not carry - the generator and PropertyEditorMetadata.h disagree",
                                               row._pName != nullptr ? row._pName : "(type)", static_cast<uint32>( row._field ), static_cast<uint32>( row._target ) );
            }

            /** @brief 타입 · 프로퍼티 · 함수 · 열거자가 함께 든 표시 이름 · 툴팁 · 커스텀 메타 칸을 넣습니다. 그 칸이 아니면 false 입니다. */
            static bool applyDisplayRow( EditorDisplayMetadata& outMetadata, const EditorMetadataRowTable::Row& row )
            {
                switch ( row._field )
                {
                    case EditorMetadataRowTable::Row::Field::DisplayName:
                    {
                        outMetadata._displayName = row._pText;
                        return true;
                    }
                    case EditorMetadataRowTable::Row::Field::Tooltip:
                    {
                        outMetadata._tooltip = row._pText;
                        return true;
                    }
                    case EditorMetadataRowTable::Row::Field::CustomMeta:
                    {
                        addCustomMeta( outMetadata._mapCustomMeta, row );
                        return true;
                    }
                    default:
                    {
                        return false;
                    }
                }
            }

            /** @brief 타입 · 프로퍼티 · 함수의 범주 칸과 표시 칸을 넣습니다. 그 칸이 아니면 false 입니다. */
            static bool applyDisplayRow( EditorCategoryMetadata& outMetadata, const EditorMetadataRowTable::Row& row )
            {
                if ( row._field != EditorMetadataRowTable::Row::Field::Category )
                    return applyDisplayRow( static_cast<EditorDisplayMetadata&>( outMetadata ), row );
                outMetadata._category = row._pText;
                return true;
            }

            static void applyRow( TypeEditorMetadata& outMetadata, const EditorMetadataRowTable::Row& row )
            {
                if ( row._field == EditorMetadataRowTable::Row::Field::HideInMenu )
                    outMetadata._bHideInMenu = SW_TRUE;
                else if ( applyDisplayRow( outMetadata, row ) == false )
                    failUnknownField( row );
            }

            static void applyRow( PropertyEditorMetadata& outMetadata, const EditorMetadataRowTable::Row& row )
            {
                switch ( row._field )
                {
                    case EditorMetadataRowTable::Row::Field::EditCondition:
                    {
                        outMetadata._editCondition = row._pText;
                        break;
                    }
                    case EditorMetadataRowTable::Row::Field::VisibleCondition:
                    {
                        outMetadata._visibleCondition = row._pText;
                        break;
                    }
                    case EditorMetadataRowTable::Row::Field::FileFilter:
                    {
                        outMetadata._fileFilter = row._pText;
                        break;
                    }
                    case EditorMetadataRowTable::Row::Field::Watch:
                    {
                        outMetadata._watch = row._pText;
                        break;
                    }
                    case EditorMetadataRowTable::Row::Field::Inspector: // 낱말은 파서가 확인했다(`DeclarationValidator::isInspectorModeAllowed`)
                    {
                        outMetadata._inspector = string_view{ row._pText } == "Custom" ? PropertyEditorMetadata::InspectorMode::Custom : PropertyEditorMetadata::InspectorMode::Hidden;
                        break;
                    }
                    case EditorMetadataRowTable::Row::Field::ColorHDR:
                    {
                        outMetadata._bColorHDR = SW_TRUE;
                        break;
                    }
                    case EditorMetadataRowTable::Row::Field::Multiline:
                    {
                        outMetadata._bMultiline = SW_TRUE;
                        break;
                    }
                    case EditorMetadataRowTable::Row::Field::UIMinRange:
                    {
                        outMetadata._uiMinRange     = row._number;
                        outMetadata._bHasUIMinRange = SW_TRUE;
                        break;
                    }
                    case EditorMetadataRowTable::Row::Field::UIMaxRange:
                    {
                        outMetadata._uiMaxRange     = row._number;
                        outMetadata._bHasUIMaxRange = SW_TRUE;
                        break;
                    }
                    default:
                    {
                        if ( applyDisplayRow( outMetadata, row ) == false )
                            failUnknownField( row );
                    }
                }
            }

            static void applyRow( FunctionEditorMetadata& outMetadata, const EditorMetadataRowTable::Row& row )
            {
                switch ( row._field )
                {
                    case EditorMetadataRowTable::Row::Field::EditorPreview:
                    {
                        outMetadata._editorPreview = row._pText;
                        break;
                    }
                    case EditorMetadataRowTable::Row::Field::CallInEditor:
                    {
                        outMetadata._bCallInEditor = SW_TRUE;
                        break;
                    }
                    case EditorMetadataRowTable::Row::Field::DevCommand:
                    {
                        outMetadata._devCommand  = row._pText;
                        outMetadata._bDevCommand = SW_TRUE;
                        break;
                    }
                    case EditorMetadataRowTable::Row::Field::Watch:
                    {
                        outMetadata._watch = row._pText;
                        break;
                    }
                    case EditorMetadataRowTable::Row::Field::WallWatch:
                    {
                        outMetadata._watch      = row._pText;
                        outMetadata._bWallClock = SW_TRUE;
                        break;
                    }
                    default:
                    {
                        if ( applyDisplayRow( outMetadata, row ) == false )
                            failUnknownField( row );
                    }
                }
            }

            static void applyRow( EnumeratorEditorMetadata& outMetadata, const EditorMetadataRowTable::Row& row )
            {
                switch ( row._field )
                {
                    case EditorMetadataRowTable::Row::Field::Hidden:
                        outMetadata._bHidden = SW_TRUE;
                        break;
                    case EditorMetadataRowTable::Row::Field::Color:
                        outMetadata._color = hashed_string{ row._pText };
                        break;
                    case EditorMetadataRowTable::Row::Field::Unit:
                        outMetadata._unit = row._pText;
                        break;
                    default:
                        if ( applyDisplayRow( outMetadata, row ) == false )
                            failUnknownField( row );
                }
            }
        };
    } // namespace

    const string* EditorMetadata::findCustomMeta( const hashed_string& key ) const noexcept
    {
        const auto iter = _mapCustomMeta.find( key );
        return iter != _mapCustomMeta.end() ? &iter->second : nullptr;
    }

    EditorCategoryMetadata::EditorCategoryMetadata() noexcept
        : _category{ constant::reflection::kDefaultCategory }
    {
    }

    TypeEditorMetadata::TypeEditorMetadata() noexcept
        : _bHideInMenu{ SW_FALSE }
        , _reservedFlags{ 0 }
    {
    }

    const TypeEditorMetadata& TypeEditorMetadata::getDefault() noexcept
    {
        static const TypeEditorMetadata s_default{};
        return s_default;
    }

    PropertyEditorMetadata::PropertyEditorMetadata() noexcept
        : _editCondition{}
        , _visibleCondition{}
        , _fileFilter{}
        , _watch{}
        , _uiMinRange{ 0.0f }
        , _uiMaxRange{ 1.0f }
        , _inspector{ InspectorMode::Default }
        , _bHasUIMinRange{ SW_FALSE }
        , _bHasUIMaxRange{ SW_FALSE }
        , _bColorHDR{ SW_FALSE }
        , _bMultiline{ SW_FALSE }
        , _reservedDisplay{ 0 }
    {
    }

    const PropertyEditorMetadata& PropertyEditorMetadata::getDefault() noexcept
    {
        static const PropertyEditorMetadata s_default{};
        return s_default;
    }

    FunctionEditorMetadata::FunctionEditorMetadata() noexcept
        : _editorPreview{}
        , _devCommand{}
        , _watch{}
        , _bCallInEditor{ SW_FALSE }
        , _bDevCommand{ SW_FALSE }
        , _bWallClock{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    const FunctionEditorMetadata& FunctionEditorMetadata::getDefault() noexcept
    {
        static const FunctionEditorMetadata s_default{};
        return s_default;
    }

    EnumeratorEditorMetadata::EnumeratorEditorMetadata() noexcept
        : _color{}
        , _unit{}
        , _bHidden{ SW_FALSE }
        , _reservedFlags{ 0 }
    {
    }

    const EnumeratorEditorMetadata& EnumeratorEditorMetadata::getDefault() noexcept
    {
        static const EnumeratorEditorMetadata s_default{};
        return s_default;
    }

    const EnumeratorEditorMetadata& EnumEditorMetadata::findEnumerator( const hashed_string& name ) const noexcept
    {
        const auto iter = _mapEnumerator.find( name );
        return iter != _mapEnumerator.end() ? iter->second : EnumeratorEditorMetadata::getDefault();
    }

    void TypeEditorMetadataSource::fill( TypeEditorMetadataSet& outSet ) const
    {
        for ( uint32 rowIndex = 0; rowIndex < _rowCount; ++rowIndex )
        {
            const EditorMetadataRowTable::Row& row = _pRow[rowIndex];
            switch ( row._target )
            {
                case EditorMetadataRowTable::Row::Target::Type:
                    PropertyEditorMetadataInternal::applyRow( outSet._type, row );
                    break;
                case EditorMetadataRowTable::Row::Target::Property:
                    PropertyEditorMetadataInternal::applyRow( outSet.addProperty( hashed_string{ row._pName } ), row );
                    break;
                case EditorMetadataRowTable::Row::Target::Event:
                    PropertyEditorMetadataInternal::applyRow( outSet.addEvent( hashed_string{ row._pName } ), row );
                    break;
                case EditorMetadataRowTable::Row::Target::Function:
                    PropertyEditorMetadataInternal::applyRow( outSet.addFunction( hashed_string{ row._pName } ), row );
                    break;
                case EditorMetadataRowTable::Row::Target::Enum:
                case EditorMetadataRowTable::Row::Target::Enumerator:
                    PropertyEditorMetadataInternal::failUnknownField( row );
            }
        }
    }

    void EnumEditorMetadataSource::fill( EnumEditorMetadata& outMetadata ) const
    {
        for ( uint32 rowIndex = 0; rowIndex < _rowCount; ++rowIndex )
        {
            const EditorMetadataRowTable::Row& row = _pRow[rowIndex];
            if ( row._target == EditorMetadataRowTable::Row::Target::Enumerator )
                PropertyEditorMetadataInternal::applyRow( outMetadata.addEnumerator( hashed_string{ row._pName } ), row );
            else if ( row._target == EditorMetadataRowTable::Row::Target::Enum && row._field == EditorMetadataRowTable::Row::Field::CustomMeta )
                PropertyEditorMetadataInternal::addCustomMeta( outMetadata._mapCustomMeta, row );
            else
                PropertyEditorMetadataInternal::failUnknownField( row );
        }
    }

} // namespace sw
