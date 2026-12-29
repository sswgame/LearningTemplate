/**
 * @file GameDataXML.h
 * @brief 게임 데이터 카탈로그의 읽기 묶음 — 파일 · 글을 열어 카탈로그의 루트 읽기에 넘기는 것과 리플렉션 Def 로 원소를 읽는 것입니다.
 * @details 속성은 `PROPERTY` 구조체로만 읽는다(`XMLFields`). 이름을 데이터가 정하는 속성은 `PROPERTY( ExtraAttributes )` 목록이 받는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLElementValueRead.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

namespace sw
{
    class ValidationContext;
    struct FloatCurve;
    struct TypeInfo;

    class XMLCatalogRoot;

    /**
     * @struct GameDataXML
     * @brief 카탈로그(작물, 무기, 블록, 코스터 레이아웃, 몬스터 등)가 저마다 적던 "문서를 열고, 루트를 찾고, 실패하면 경고한다"를 한 곳에 모읍니다.
     * @details 경고 문구가 같아야 로그를 걸러 보기 쉽다. 읽기의 오류는 문맥(`ValidationContext`)에 적고, 로그는 문서를 다 읽은 자리(`XMLCatalogLoader`)가 한 번 낸다.
     */
    struct SW_GAME_API GameDataXML
    {
        /**
         * @brief 에셋 경로의 XML 을 열어 @p pRootName 루트를 카탈로그의 루트 읽기(@p pLoadRoot)에 넘깁니다. 문서나 루트가 없거나 읽은 것이 없으면 false 입니다.
         * @details 카탈로그마다 같았던 `loadFromAsset` 의 몸통이다. 카탈로그는 이 한 줄만 두면 된다.
         * @code
         *     bool CropCatalog::loadFromAsset( const AssetID& assetID ) { const string_view path = assetID.view(); return GameDataXML::loadFromAsset( *this, &CropCatalog::loadRoot, path, "CropCatalog" ); }
         * @endcode
         *          루트 읽기의 반환과 성공 판정은 `XMLCatalog` 과 같다(`XMLCatalogLoader::isLoaded` 이고 문맥에 오류가 없어야 한다).
         *          멤버 포인터를 카탈로그 안에서 넘기므로 루트 읽기는 비공개로 둘 수 있다.
         *          새 @p TLoader 에 읽고 통과해야 @p loader 로 옮긴다(`StagedRead`). 실패하면 @p loader 는 부르기 전 값 그대로라 부르는 쪽이 먼저 비우거나 사본을 들지 않는다.
         */
        template <typename TLoader, typename TResult>
        [[nodiscard]] static bool loadFromAsset( TLoader& loader, TResult ( TLoader::*pLoadRoot )( const XMLCatalogRoot&, ValidationContext& ), const AssetID& assetID, const utf8* pRootName )
        {
            return StagedRead::into( loader, [&]( TLoader& staged )
            {
                RootCall<TLoader, TResult> call{ staged, pLoadRoot };
                return XMLCatalogLoader::loadFromAsset( &call, &RootCall<TLoader, TResult>::invoke, assetID, pRootName, XMLCatalogLoader::CookedRowCheck::Skip );
            } );
        }
        /** @brief `loadFromAsset` 의 XML 문자열 버전입니다. 테스트와 에디터 미리보기(`loadFromDetachedText`)가 씁니다. */
        template <typename TLoader, typename TResult>
        [[nodiscard]] static bool loadFromDetachedText( TLoader& loader, TResult ( TLoader::*pLoadRoot )( const XMLCatalogRoot&, ValidationContext& ), string_view xmlText, string_view sourceName,
                                                        const utf8* pRootName )
        {
            return StagedRead::into( loader, [&]( TLoader& staged )
            {
                RootCall<TLoader, TResult> call{ staged, pLoadRoot };
                return XMLCatalogLoader::loadFromDetachedText( &call, &RootCall<TLoader, TResult>::invoke, xmlText, sourceName, pRootName );
            } );
        }

        /** @brief `loadFromAsset` 에 다른 카탈로그(기술, 코스터 설계)를 함께 넘기는 버전입니다. 루트 읽기가 `( root, 다른 카탈로그, 검사 문맥 )` 을 받습니다. */
        template <typename TLoader, typename TResult, typename TContext>
        [[nodiscard]] static bool loadFromAsset( TLoader& loader, TResult ( TLoader::*pLoadRoot )( const XMLCatalogRoot&, const TContext&, ValidationContext& ), const TContext& context,
                                                 const AssetID& assetID, const utf8* pRootName )
        {
            return StagedRead::into( loader, [&]( TLoader& staged )
            {
                RootCallWithContext<TLoader, TResult, TContext> call{ staged, pLoadRoot, context };
                return XMLCatalogLoader::loadFromAsset( &call, &RootCallWithContext<TLoader, TResult, TContext>::invoke, assetID, pRootName, XMLCatalogLoader::CookedRowCheck::Skip );
            } );
        }
        /** @brief `loadFromDetachedText` 에 다른 카탈로그를 함께 넘기는 버전입니다. */
        template <typename TLoader, typename TResult, typename TContext>
        [[nodiscard]] static bool loadFromDetachedText( TLoader& loader, TResult ( TLoader::*pLoadRoot )( const XMLCatalogRoot&, const TContext&, ValidationContext& ), const TContext& context,
                                                        string_view xmlText, string_view sourceName, const utf8* pRootName )
        {
            return StagedRead::into( loader, [&]( TLoader& staged )
            {
                RootCallWithContext<TLoader, TResult, TContext> call{ staged, pLoadRoot, context };
                return XMLCatalogLoader::loadFromDetachedText( &call, &RootCallWithContext<TLoader, TResult, TContext>::invoke, xmlText, sourceName, pRootName );
            } );
        }

        /** @brief 원소 하나를 새 @p TDef 로 읽어 돌려줍니다. 스스로 읽는 정의(`load` 멤버, 예: `LockDef`)는 그 읽기를, 아니면 스키마 읽기를 부릅니다. */
        template <typename TDef>
        [[nodiscard]] static PropertyReadResult<TDef> readDef( const XMLNode& node, ValidationContext& context )
        {
            if constexpr ( XMLElementValueRead::HasOwnRead<TDef>::value )
            {
                PropertyReadResult<TDef> result{};
                result._bValid = result._value.load( node, context );
                return result;
            }
            else
            {
                return XMLFields::readProperties<TDef>( node, context );
            }
        }
        /**
         * @brief 정의 줄 @p node 에 @p TDef 의 칸이 아닌 자식 원소가 없으면 true 입니다. 있으면 하나마다 오류(`Xml.UnknownElement`)를 적습니다.
         * @details 스키마 읽기(`XMLFields::readProperties`)는 속성과 자식 칸만 보아, 오타 난 자식 원소가 말없이 버려진다. 스스로 읽는 정의(`load` 멤버)는 제 읽기가 자식을 본다.
         */
        template <typename TDef>
        [[nodiscard]] static bool hasOnlyDefChildren( const XMLNode& node, ValidationContext& context )
        {
            if constexpr ( XMLElementValueRead::HasOwnRead<TDef>::value )
                return true;
            else
                return XMLFields::hasOnlyFieldChildren<TDef>( node, context );
        }
        /**
         * @brief 자식 원소를 받는 곳이 없는 줄(잎)을 @p TDef 로 읽습니다 — `readDef` 에 더해, 칸이 아닌 자식 원소가 있으면 오류를 적고 결과를 무효로 합니다(`hasOnlyDefChildren`).
         * @details 읽은 뒤 그 줄의 자식을 제 표로 읽는 곳(표가 모르는 자식을 알린다)만 `readDef` 를 쓴다. 손으로 읽는 줄이 `readDef` 만 부르고 자식을 보지 않으면 오타 난 자식 원소가 조용히 사라진다.
         */
        template <typename TDef>
        [[nodiscard]] static PropertyReadResult<TDef> readLeafDef( const XMLNode& node, ValidationContext& context )
        {
            PropertyReadResult<TDef> result = readDef<TDef>( node, context );
            result._bValid                  = hasOnlyDefChildren<TDef>( node, context ) && result._bValid;
            return result;
        }
        /**
         * @brief 문맥만 받는 공용 읽기 @p read( ValidationContext& ) 를 빈 문맥에 돌리고, 남은 결과를 @p source 의 경로(원문이 있으면 줄)를 단 @p node 의 오류로 @p context 에 옮깁니다. @p read 의 결과를 돌려줍니다.
         * @details 문맥 하나에 여러 파일의 결과를 모으는 읽기(외형 데이터)가 쓴다. 옮기기는 `XMLSourceText::addIssues` 이고 결과는 모두 오류가 된다.
         *          문맥의 출처 이름을 바꾸지 않으므로 손으로 적는 오류(`"%#: …", 경로`)와 글 꼴이 같고, 출처 이름을 보지 않는 `joinMessages` 에도 파일 이름이 남는다.
         */
        template <typename TRead>
        [[nodiscard]] static bool relayIssues( const XMLSourceText& source, const XMLNode& node, ValidationContext& context, TRead&& read )
        {
            return relayIssuesErased( source, node, context, static_cast<void*>( &read ), []( void* pRead, ValidationContext& issues ) -> bool
            { return ( *static_cast<std::remove_reference_t<TRead>*>( pRead ) )( issues ); } );
        }
        /** @brief 속성을 갖지 않는 루트 @p root 에 적힌 속성마다 오류(`Xml.UnknownAttribute`)를 적습니다. 오류는 `relayIssues` 처럼 @p source 의 경로를 단다. */
        static void reportRootAttributes( const XMLNode& root, const XMLSourceText& source, ValidationContext& context );
        /** @brief `readDef` 의 다른 파일 판입니다. 오류는 `relayIssues` 처럼 @p source 의 경로를 단다. */
        template <typename TDef>
        [[nodiscard]] static PropertyReadResult<TDef> readDef( const XMLNode& node, const XMLSourceText& source, ValidationContext& context )
        {
            PropertyReadResult<TDef> result{};
            (void)relayIssues( source, node, context, [&]( ValidationContext& issues )
            {
                result = readDef<TDef>( node, issues );
                return result._bValid;
            } ); // 성공 여부는 result 에 있다
            return result;
        }
        /** @brief `readLeafDef` 의 다른 파일 판입니다. 오류는 `relayIssues` 처럼 @p source 의 경로를 단다. */
        template <typename TDef>
        [[nodiscard]] static PropertyReadResult<TDef> readLeafDef( const XMLNode& node, const XMLSourceText& source, ValidationContext& context )
        {
            PropertyReadResult<TDef> result{};
            (void)relayIssues( source, node, context, [&]( ValidationContext& issues )
            {
                result = readLeafDef<TDef>( node, issues );
                return result._bValid;
            } ); // 성공 여부는 result 에 있다
            return result;
        }
        /** @brief `XMLFields::overlayProperties`(적지 않은 칸은 @p inoutDef 의 지금 값을 둔다)의 다른 파일 판입니다. 오류는 `relayIssues` 처럼 @p source 의 경로를 단다. */
        template <typename TDef>
        [[nodiscard]] static bool overlayProperties( const XMLNode& node, TDef& inoutDef, const XMLSourceText& source, ValidationContext& context )
        {
            return relayIssues( source, node, context, [&]( ValidationContext& issues )
            { return XMLFields::overlayProperties( node, inoutDef, issues ); } );
        }

        /**
         * @brief 원소 하나를 스키마 @p TDef 로 읽어 카탈로그에 더합니다. 스키마 오류 · 칸이 아닌 자식 원소 · 겹친 id 면 더하지 않고 false 입니다(오타 하나가 앞 정의를 말없이 덮어쓰지 않게 한다).
         * @details 줄은 여기서 카탈로그에 들어가 읽은 뒤 자식을 받는 곳이 없다 — 잎으로 읽는다(`readLeafDef`).
         */
        template <typename TDef, typename TBase, auto TKeyMember>
        [[nodiscard]] static bool readInto( const XMLNode& node, ValidationContext& context, GameCatalog<TDef, TBase, TKeyMember>& outCatalog )
        {
            auto [def, bValid] = readLeafDef<TDef>( node, context );
            if ( bValid == false )
                return false;
            return addUnique( def, context, outCatalog );
        }
        /** @brief 손으로 읽은 정의를 카탈로그에 더합니다. id 가 비었거나 겹쳤으면 더하지 않고 @p context 에 오류를 적고 false 입니다. */
        template <typename TDef, typename TBase, auto TKeyMember>
        [[nodiscard]] static bool addUnique( const TDef& def, ValidationContext& context, GameCatalog<TDef, TBase, TKeyMember>& outCatalog )
        {
            return validateAdded( outCatalog.tryAdd( def ), context );
        }
        /** @brief `addUnique` 의 다른 파일 판입니다. 오류는 `relayIssues` 처럼 @p source 의 경로를 단 @p node 의 오류다. */
        template <typename TDef, typename TBase, auto TKeyMember>
        [[nodiscard]] static bool addUnique( const TDef& def, const XMLNode& node, const XMLSourceText& source, ValidationContext& context, GameCatalog<TDef, TBase, TKeyMember>& outCatalog )
        {
            return relayIssues( source, node, context, [&]( ValidationContext& issues )
            { return addUnique( def, issues, outCatalog ); } );
        }
        /**
         * @brief 여러 파일이 한 카탈로그에 더하는 곳의 `addUnique` 입니다. 겹친 id 오류에 먼저 정의한 정의의 출처 칸 @p TOriginMember(파일 이름)를 함께 적는다.
         * @details 오류 글에 적힌 새 파일만으로는 어느 파일과 겹쳤는지 모른다. 데이터 작성자가 두 파일을 다 찾게 한다.
         * @code
         *     (void)GameDataXML::addUnique<&CharacterAppearanceDef::_source>( def, node, source, context, _presetCatalog );
         * @endcode
         */
        template <auto TOriginMember, typename TDef, typename TBase, auto TKeyMember>
        [[nodiscard]] static bool addUnique( const TDef& def, const XMLNode& node, const XMLSourceText& source, ValidationContext& context, GameCatalog<TDef, TBase, TKeyMember>& outCatalog )
        {
            return relayIssues( source, node, context, [&]( ValidationContext& issues )
            {
                const expected<int32> added = outCatalog.tryAdd( def );
                if ( added.has_value() )
                    return true;
                const TDef* const pFirst = outCatalog.find( outCatalog.getKey( def ) );
                reportAddFailed( issues, added.error(), pFirst != nullptr ? string_view( ( pFirst->*TOriginMember ).c_str() ) : string_view{} );
                return false;
            } );
        }
        /**
         * @brief 정의 하나에 든 자식 목록 @p outList 에 원소를 더합니다. 키는 @p TKeyMember 칸이고, `nullptr` 면 원소 자체(이름 목록)입니다.
         *        키가 비었거나 이미 있으면 더하지 않고 @p node 의 오류(`GameDataXML.EmptyID` · `GameDataXML.DuplicateID`)를 적고 false 입니다.
         * @details 목록은 리플렉션 vector 칸이거나 다른 형식이 vector 로 받는 값(지글 묶음 · 주름 표 · 견본 색)이라 `GameCatalog` 로 바꾸지 않는다(맵을 함께 들면 받는 쪽이 vector 를 다시 지어야 한다).
         *          오류 글에는 원소 이름과 주인 id(@p ownerID)를 단다. 한 파일에 같은 원소가 여러 주인 아래 있어 키만으로는 어디인지 모른다.
         */
        template <auto TKeyMember, typename TEntry>
        [[nodiscard]] static bool addUnique( const TEntry& entry, const XMLNode& node, const XMLSourceText& source, ValidationContext& context, vector<TEntry>& outList, string_view ownerID )
        {
            const auto& key       = getEntryKey<TKeyMember>( entry );
            const bool  bRepeated = ContainerUtil::containsIf( outList, [&]( const TEntry& other )
            { return getEntryKey<TKeyMember>( other ) == key; } );
            if ( key.empty() || bRepeated )
            {
                reportEntryAddFailed( source, node, context, key.c_str(), ownerID );
                return false;
            }
            outList.push_back( entry );
            return true;
        }
        /** @brief 카탈로그의 더하기 API(`addFighter` 처럼 더하기 전후에 일을 하는 것)의 결과를 판정합니다. 더하지 못했으면 @p context 에 까닭을 오류로 적고 false 입니다. */
        [[nodiscard]] static bool validateAdded( const expected<int32>& added, ValidationContext& context )
        {
            if ( added.has_value() )
                return true;
            reportAddFailed( context, added.error() );
            return false;
        }
        /** @brief 원소 하나를 스키마 @p TDef 로 읽어 목록에 더합니다. 스키마 오류나 칸이 아닌 자식 원소가 있으면 더하지 않고 false 입니다(잎으로 읽는다, `readLeafDef`). */
        template <typename TDef>
        [[nodiscard]] static bool readInto( const XMLNode& node, ValidationContext& context, vector<TDef>& outList )
        {
            auto [def, bValid] = readLeafDef<TDef>( node, context );
            if ( bValid == false )
                return false;
            outList.push_back( std::move( def ) );
            return true;
        }
        /**
         * @brief @p parent 의 @p pElement 자식을 모두 스키마 @p TDef 로 읽어 목록 뒤에 붙입니다. 하나라도 틀리면 false 입니다.
         * @details 틀린 원소만 빼고 끝까지 읽는다(오류를 한 번에 다 보인다). 카탈로그마다 같은 `findChild` · `findNextSibling` 루프를 적던 자리다.
         */
        template <typename TDef>
        [[nodiscard]] static bool readChildrenInto( const XMLNode& parent, const utf8* pElement, ValidationContext& context, vector<TDef>& outList )
        {
            bool bValid = true;
            for ( const XMLNode node : parent.children( pElement ) )
            {
                bValid = readInto( node, context, outList ) && bValid;
            }
            return bValid;
        }
        /**
         * @brief `readChildrenInto` 에 원소 읽기를 맡기는 버전입니다 — 스키마 읽기 뒤에 검사가 붙거나 손으로 읽는 원소가 씁니다.
         * @details @p readElement 는 둘 중 하나다. 스키마 읽기 뒤에 검사가 붙는 원소는 `PropertyReadResult<TDef>( const XMLNode& )` 로 새 값을 돌려준다
         *          (`XMLFields::readProperties` 와 같은 꼴이라 미리 채운 값 위에 읽을 수 없다). 지금 값 위에 덮어 읽거나 스키마가 아닌 값(`GameActionCall`)을 채우는 원소는
         *          `bool( const XMLNode&, TDef& )` 이고, 이 함수가 만든 새 `TDef` 를 받는다. 오류는 읽기가 남긴다. 실패한 원소는 붙이지 않고 끝까지 읽는다(스키마 버전과 같은 약속).
         * @code
         *     bValid = GameDataXML::readChildrenInto( node, "Weapon", mode._listWeapon, [&]( const XMLNode& child ) { return readWeapon( child, context ); } ) && bValid;
         * @endcode
         */
        template <typename TDef, typename TReadElement>
        [[nodiscard]] static bool readChildrenInto( const XMLNode& parent, const utf8* pElement, vector<TDef>& outList, TReadElement&& readElement )
        {
            bool bValid = true;
            for ( const XMLNode node : parent.children( pElement ) )
            {
                if constexpr ( std::is_invocable_v<TReadElement&, const XMLNode&> )
                {
                    PropertyReadResult<TDef> read = readElement( node );
                    if ( read._bValid )
                        outList.push_back( std::move( read._value ) );
                    else
                        bValid = false;
                }
                else
                {
                    TDef def;
                    if ( readElement( node, def ) )
                        outList.push_back( std::move( def ) );
                    else
                        bValid = false;
                }
            }
            return bValid;
        }

        /**
         * @brief @p parent 의 첫 @p pElement 자식(`<Curve>`)이 든 `<Key>`(`FloatCurveKey` 의 칸)를 읽어 @p outCurve 를 채웁니다. 먼저 키를 비웁니다.
         * @details `time` · `value` 는 필수이고 값이 @p minValue 아래면 오류다(자르지 않는다). `interpolation` 은 `CurveInterpolation` 이름이고 적지 않으면 `Linear` 다. 자동 접선 키는 이웃 키로 센다.
         *          원소가 없으면 키도 없다(커브가 대체값을 쓴다). 모르는 속성 · 원소 · 보간 이름, 빠진 · 깨진 값이 있으면 오류를 남기고 false 를 반환한다(그 키는 넣지 않는다).
         *          손 읽기 정본(`XMLReadUtil`)이 아니라 여기 있는 까닭: 엔진의 Serialization 과 Utility(`FloatCurve`)가 같은 층이라 서로 include 하지 못한다.
         * @code
         *     <Curve><Key time="0" value="0.5"/><Key time="600" value="2" interpolation="Cubic"/></Curve>
         * @endcode
         */
        [[nodiscard]] static bool readFloatCurve( const XMLNode& parent, const utf8* pElement, float32 minValue, FloatCurve& outCurve, ValidationContext& context );
        /** @brief `readFloatCurve` 의 몸통입니다 — 이미 찾은 곡선 원소(카탈로그 표의 줄)를 읽습니다. */
        [[nodiscard]] static bool readFloatCurveElement( const XMLNode& curveNode, float32 minValue, FloatCurve& outCurve, ValidationContext& context );

        /**
         * @brief 카탈로그에 더하지 못한 까닭(`GameCatalog::tryAdd` 의 오류 꼴)을 @p context 에 오류로 적습니다(`GameDataXML.DuplicateID` · `GameDataXML.EmptyID`).
         * @details `GameCatalog` 가 아닌 표로 같은 판정을 하는 카탈로그(`AbilityCatalog`)도 이것으로 적는다. 템플릿 밖에 두어 이 헤더가 검사 문맥 헤더를 끌어오지 않게 한다.
         *          @p firstSource 가 있으면 겹친 id 오류에 먼저 정의한 파일 이름을 단다.
         */
        static void reportAddFailed( ValidationContext& context, const Error& error, string_view firstSource = {} );

    private:
        /** @brief `relayIssues` 의 몸통입니다. 검사 문맥을 만드는 일을 .cpp 에 두어 이 헤더가 검사 문맥 헤더를 끌어오지 않게 한다. */
        static bool relayIssuesErased( const XMLSourceText& source, const XMLNode& node, ValidationContext& context, void* pRead, bool ( *pfnRead )( void*, ValidationContext& ) );
        /** @brief 자식 목록에 더하지 못한 까닭(빈 키 · 겹친 키 @p key)을 @p node 의 오류로 적습니다. */
        static void reportEntryAddFailed( const XMLSourceText& source, const XMLNode& node, ValidationContext& context, string_view key, string_view ownerID );
        /** @brief 자식 목록 원소의 키입니다. @p TKeyMember 가 `nullptr` 면 원소 자체다. */
        template <auto TKeyMember, typename TEntry>
        static const auto& getEntryKey( const TEntry& entry )
        {
            if constexpr ( std::is_member_object_pointer_v<decltype( TKeyMember )> )
                return entry.*TKeyMember;
            else
                return entry;
        }

        template <typename TLoader, typename TResult>
        struct RootCall
        {
            TLoader& loader;
            TResult ( TLoader::*pLoadRoot )( const XMLCatalogRoot&, ValidationContext& );

            static bool invoke( void* pCall, const XMLCatalogRoot& root, ValidationContext& context )
            {
                RootCall& call = *static_cast<RootCall*>( pCall );
                return XMLCatalogLoader::isLoaded( ( call.loader.*call.pLoadRoot )( root, context ) );
            }
        };
        template <typename TLoader, typename TResult, typename TContext>
        struct RootCallWithContext
        {
            TLoader& loader;
            TResult ( TLoader::*pLoadRoot )( const XMLCatalogRoot&, const TContext&, ValidationContext& );
            const TContext& context;

            static bool invoke( void* pCall, const XMLCatalogRoot& root, ValidationContext& issues )
            {
                RootCallWithContext& call = *static_cast<RootCallWithContext*>( pCall );
                return XMLCatalogLoader::isLoaded( ( call.loader.*call.pLoadRoot )( root, call.context, issues ) );
            }
        };
    };
} // namespace sw
