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
    SW_DEFINE_REGISTRY( TypeEditorMetadataSource::getEntries, RegistrationList<const TypeEditorMetadataSource>, RegistrationOrder::Insertion )
    SW_DEFINE_REGISTRY( EnumEditorMetadataSource::getEntries, RegistrationList<const EnumEditorMetadataSource>, RegistrationOrder::Insertion )

    namespace
    {
        struct PropertyEditorMetadataInternal
        {
            /** @brief 그 대상에 없는 칸입니다 — 생성기가 낸 줄과 엔진 메타데이터 구조가 어긋났다. */
            [[noreturn]] static void failUnknownField( const EditorMetadataRowTable::Row& row )
            {
                FatalFormat::reportFatalError( "Editor metadata row of '%#' has field %# that its target %# does not carry - the generator and PropertyEditorMetadata.h disagree",
                                               row._pName != nullptr ? row._pName : "(type)", static_cast<uint32>( row._field ), static_cast<uint32>( row._target ) );
            }

            // 줄 하나의 값을 칸에 넣는다. 칸 형식(`EditorFieldType`)마다 한 벌이다.
            static void storeValue( bool& outValue, const EditorMetadataRowTable::Row& ) { outValue = true; }
            static void storeValue( string& outValue, const EditorMetadataRowTable::Row& row ) { outValue = row._pText; }
            static void storeValue( hashed_string& outValue, const EditorMetadataRowTable::Row& row ) { outValue = hashed_string{ row._pText }; }
            static void storeValue( optional<string>& outValue, const EditorMetadataRowTable::Row& row ) { outValue = string{ row._pText }; }
            static void storeValue( optional<float32>& outValue, const EditorMetadataRowTable::Row& row ) { outValue = row._number; }
            /** @brief 낱말은 파서가 확인했습니다(`DeclarationValidator::isInspectorModeAllowed`). */
            static void storeValue( EditorFieldType::InspectorMode& outValue, const EditorMetadataRowTable::Row& row )
            {
                outValue = string_view{ row._pText } == "Custom" ? EditorFieldType::InspectorMode::Custom : EditorFieldType::InspectorMode::Hidden;
            }
            /** @brief 같은 키가 이미 있으면 먼저 적은 값이 남습니다. */
            static void storeValue( EditorCustomMeta& outValue, const EditorMetadataRowTable::Row& row ) { outValue._mapValue.emplace( hashed_string{ row._pKey }, string{ row._pText } ); }

            // 칸 고르기 — 표의 Display · Editor 줄마다 갈래 하나가 나온다.
#define SW_EDITOR_CASE_Display( Field, Key, Member ) \
    case EditorMetadataRowTable::Row::Field::Key:    \
    {                                                \
        storeValue( outMetadata.Member, row );       \
        break;                                       \
    }
#define SW_EDITOR_CASE_Editor SW_EDITOR_CASE_Display
#define SW_EDITOR_CASE_Runtime( Field, Key, Member )
#define SW_EDITOR_CASE_Manual( Field, Key, Member )

            static void applyRow( TypeEditorMetadata& outMetadata, const EditorMetadataRowTable::Row& row )
            {
                switch ( static_cast<EditorMetadataRowTable::Row::ReflectField>( row._field ) )
                {
#define REGISTER_REFLECT_FIELD( Key, Type, Member, Emit ) SW_EDITOR_CASE_##Emit( ReflectField, Key, Member )
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
                    default:
                    {
                        failUnknownField( row );
                    }
                }
            }

            static void applyRow( PropertyEditorMetadata& outMetadata, const EditorMetadataRowTable::Row& row )
            {
                switch ( static_cast<EditorMetadataRowTable::Row::PropertyField>( row._field ) )
                {
#define REGISTER_PROPERTY_FIELD( Key, Type, Member, Emit ) SW_EDITOR_CASE_##Emit( PropertyField, Key, Member )
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
                    default:
                    {
                        failUnknownField( row );
                    }
                }
            }

            static void applyRow( FunctionEditorMetadata& outMetadata, const EditorMetadataRowTable::Row& row )
            {
                switch ( static_cast<EditorMetadataRowTable::Row::FunctionField>( row._field ) )
                {
#define REGISTER_FUNCTION_FIELD( Key, Type, Member, Emit ) SW_EDITOR_CASE_##Emit( FunctionField, Key, Member )
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
                    default:
                    {
                        failUnknownField( row );
                    }
                }
            }

            static void applyRow( EnumEditorMetadata& outMetadata, const EditorMetadataRowTable::Row& row )
            {
                // NOLINTNEXTLINE(readability-trivial-switch): case 는 `PredefinedAnnotationField.xxx` 의 줄이 내고, 지금 열거 칸이 하나뿐이다
                switch ( static_cast<EditorMetadataRowTable::Row::EnumField>( row._field ) )
                {
#define REGISTER_ENUM_FIELD( Key, Type, Member, Emit ) SW_EDITOR_CASE_##Emit( EnumField, Key, Member )
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
                    default:
                    {
                        failUnknownField( row );
                    }
                }
            }

            static void applyRow( EnumeratorEditorMetadata& outMetadata, const EditorMetadataRowTable::Row& row )
            {
                switch ( static_cast<EditorMetadataRowTable::Row::EnumeratorField>( row._field ) )
                {
#define REGISTER_ENUMERATOR_FIELD( Key, Type, Member, Emit ) SW_EDITOR_CASE_##Emit( EnumeratorField, Key, Member )
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
                    default:
                    {
                        failUnknownField( row );
                    }
                }
            }

#undef SW_EDITOR_CASE_Display
#undef SW_EDITOR_CASE_Editor
#undef SW_EDITOR_CASE_Runtime
#undef SW_EDITOR_CASE_Manual
        };
    } // namespace

    const string* EditorCustomMeta::find( const hashed_string& key ) const noexcept
    {
        const auto iter = _mapValue.find( key );
        return iter != _mapValue.end() ? &iter->second : nullptr;
    }

    TypeEditorMetadata::TypeEditorMetadata() noexcept
        : _category{ constant::reflection::kDefaultCategory }
    {
    }

    const TypeEditorMetadata& TypeEditorMetadata::getDefault() noexcept
    {
        static const TypeEditorMetadata s_default{};
        return s_default;
    }

    PropertyEditorMetadata::PropertyEditorMetadata() noexcept
        : _category{ constant::reflection::kDefaultCategory }
    {
    }

    const PropertyEditorMetadata& PropertyEditorMetadata::getDefault() noexcept
    {
        static const PropertyEditorMetadata s_default{};
        return s_default;
    }

    FunctionEditorMetadata::FunctionEditorMetadata() noexcept
        : _category{ constant::reflection::kDefaultCategory }
    {
    }

    const FunctionEditorMetadata& FunctionEditorMetadata::getDefault() noexcept
    {
        static const FunctionEditorMetadata s_default{};
        return s_default;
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
            else if ( row._target == EditorMetadataRowTable::Row::Target::Enum )
                PropertyEditorMetadataInternal::applyRow( outMetadata, row );
            else
                PropertyEditorMetadataInternal::failUnknownField( row );
        }
    }

} // namespace sw
