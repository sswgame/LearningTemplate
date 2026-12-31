/**
 * @file EditorEnumCommandFactory.h
 * @brief 열거형 하나를 고르는 명령들(열거자마다 하나 — 지형 붓의 하위 도구)을 등록 줄 하나로 냅니다.
 * @details 이름 · 툴팁 · 기본 키는 열거자(`ENUMERATOR( DisplayName, Tooltip, Data = { 키 } )`)에 있다. 하위 도구를 더할 때 고치는 곳은 열거자 하나다 — 명령 · 단축키 창 · 콤보가 같은 줄을 읽는다.
 *          `EditorCommandSubsystem.h` 를 보는 파일이 모두 열거 · 현지화 헤더를 읽지 않게 따로 둔다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"

#include "Editor/Base/Commands/EditorCommandInfo.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Commands/EditorKeyBinding.h"
#include "Editor/Base/Localization/EditorDataLocalization.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    /** @struct EditorEnumCommandFactory @brief 열거형을 고르는 명령들의 등록 줄을 만듭니다. */
    struct EditorEnumCommandFactory
    {
        /**
         * @brief 열거자마다 @p TSetter(`void( 열거형 )`)를 부르는 명령을 내는 등록 줄입니다. id 는 `<pIDPrefix>.<열거자 이름>` 이고 표시 · 배치 · 키 범위는 @p info 를 함께 쓴다.
         * @code
         * SW_EDITOR_REGISTER( EditorCommandRegistration, TerrainBrushMode, EditorEnumCommandFactory::make<&setBrushMode>( "terrain.brush", EditorCommandInfo( "Terrain" ).inScope( … ) ) );
         * @endcode
         */
        template <auto TSetter>
        [[nodiscard]] static constexpr EditorCommandRegistration make( const utf8* pIDPrefix, const EditorCommandInfo& info )
        {
            return EditorCommandRegistration{
                { pIDPrefix, 0 },
                "",
                "",
                info,
                nullptr,
                nullptr,
                nullptr,
                EditorCommandEdit::NoScene,
                nullptr,
                &EditorEnumCommandFactory::appendCommands<TSetter>
            };
        }

    private:
        /** @brief 정하는 함수의 인자 형식을 푸는 선언입니다(몸통은 없다). */
        template <typename TEnum>
        static TEnum getSetterArgument( void ( *pfnSetter )( TEnum ) );

        template <auto TSetter>
        static void appendCommands( const EditorCommandRegistration& registration, vector<EditorCommandDesc>& outListDesc )
        {
            using TEnum = decltype( getSetterArgument( TSetter ) );
            for ( const TEnum value : EnumRange<TEnum>{} )
            {
                EditorCommandDesc desc{};
                static_cast<EditorCommandInfo&>( desc ) = registration._info;
                desc._id                                = registration._pID;
                desc._id += ".";
                desc._id += EnumNameCache::getEnumName( value );
                desc._label     = LocalizedText::findEnum( value );
                desc._tooltip   = EditorDataLocalization::findEnumTooltip( EnumNameCache::findEnumInfo<TEnum>(), static_cast<int64>( value ) );
                desc._arrKey[0] = EnumNameCache::getEnumData<EditorKeyBinding>( value );
                desc._edit      = registration._edit;
                desc._action    = SW_DELEGATE_LAMBDA( Delegate<void( const EditorCommandTarget& )>, [value]( const EditorCommandTarget& /*target*/ )
                { TSetter( value ); } );
                outListDesc.push_back( std::move( desc ) );
            }
        }
    };
} // namespace sw::editor
