/**
 * @file ScopedCharacterCatalog.h
 * @brief 몸 프리팹 하나와 그 몸을 쓰는 캐릭터 카탈로그를 임시 도메인에 쓰는 테스트 픽스처입니다.
 * @details 카탈로그는 읽을 때 몸 프리팹을 실제로 짓는다(`CharacterCatalog::validateBody`). 정의를 손으로 채운 객체가 아니라 파일로 주어야 게임과 같은 길을 지난다.
 *          카탈로그와 프리팹의 캐시는 에셋 id 로 기억하고 도메인 이름은 케이스마다 같다 — 내용이 다르면 파일 이름도 달라야 앞 케이스의 것을 받지 않는다.
 *          쓰는 파일은 `pch.h` 바로 뒤에 `SW_TEST_INTERNAL` 을 정의한다(`ScopedScratchDomain` 이 엔진 서비스를 직접 쓴다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/File/FileUtil.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Content/AssetID.h"

#include "Game/Framework/Runtime/Gameplay/Character/CharacterCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

namespace sw::test
{
    /** @brief 파일 머리말의 픽스처입니다. 카탈로그를 쓰는 월드보다 먼저 만듭니다. 한 케이스에 하나만 둡니다(도메인을 하나만 붙일 수 있다). */
    class ScopedCharacterCatalog
    {
    public:
        static constexpr const utf8* kPlainBodyFile       = "plain_body.prefab.xml";
        static constexpr const utf8* kPlainBodyComponents = R"(<SceneComponent _localID="7201"/>)";

        /** @brief @p pBodyComponents (컴포넌트 원소들)를 가진 몸 프리팹을 @p pBodyFile 로 씁니다. */
        explicit ScopedCharacterCatalog( const utf8* pBodyFile = kPlainBodyFile, const utf8* pBodyComponents = kPlainBodyComponents )
            : _domain{}
            , _bodyID{ ScopedScratchDomain::makeID( pBodyFile ).str() }
        {
            string text = R"(<Prefab formatVersion="0" name="Body"><GameObject _schemaVersion="0" _name="Body" _bActive="true"><_listComponent>)";
            text += pBodyComponents;
            text += "</_listComponent></GameObject></Prefab>";
            writeFile( pBodyFile, text );
        }

        /** @brief 도메인에 파일 하나를 씁니다(카탈로그가 가리키는 전리품 표). 못 쓰면 케이스 실패입니다. */
        void writeFile( const utf8* pFile, string_view text ) const { SW_EXPECT_TRUE( FileUtil::writeFile( _domain.makeDiskPath( pFile ), text ).has_value() ); }

        /** @brief 이 몸을 쓰는 `<Character id="…">` 하나입니다. @p children 은 항목 안에 더할 원소입니다. */
        [[nodiscard]] string makeCharacter( const utf8* pID, string_view children ) const
        {
            string text = "<Character id=\"";
            text += pID;
            text += "\" body=\"";
            text += _bodyID;
            text += "\">";
            text += children;
            text += "</Character>";
            return text;
        }

        /** @brief @p characters 를 든 카탈로그 글입니다. @p pLootFile 은 루트가 가리킬 전리품 표 파일이고, 없으면 nullptr 입니다. */
        [[nodiscard]] static string makeText( const string& characters, const utf8* pLootFile = nullptr )
        {
            string text = "<CharacterCatalog";
            if ( pLootFile != nullptr )
            {
                text += " loot=\"";
                text += ScopedScratchDomain::makeID( pLootFile ).str();
                text += "\"";
            }
            text += ">";
            text += characters;
            text += "</CharacterCatalog>";
            return text;
        }

        /** @brief 카탈로그 글 @p text 를 @p pFile(`*.characters.xml`)로 쓰고 그것을 가리키는 참조를 줍니다. */
        [[nodiscard]] AssetRef<CharacterCatalog> write( const utf8* pFile, const string& text ) const
        {
            writeFile( pFile, text );
            return AssetRef<CharacterCatalog>( ScopedScratchDomain::makeID( pFile ).str() );
        }

    private:
        ScopedScratchDomain _domain;
        string              _bodyID; ///< 몸 프리팹의 에셋 id
    };
} // namespace sw::test
