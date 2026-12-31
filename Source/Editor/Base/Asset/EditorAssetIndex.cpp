#include "pch.h"

#include "Editor/Base/Asset/EditorAssetIndex.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/unordered_set.h"
#include "Core/Graph/DependencyGraph.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/Asset/AssetReferenceFields.h"
#include "Dev/Tools/Automation/Interface/AutomationScenario.h"

#include "Editor/Base/Asset/EditorContentScan.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetScanCache.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Data/Serialization/Inherit/AssetRedirect.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Reference/AssetMeta.h"
#include "Engine/Rendering/Graphics/Core/ShaderSourceAsset.h"

namespace sw::editor
{
    namespace
    {
        struct EditorAssetIndexInternal
        {
            /** @brief 파일 수가 이보다 적으면 나누지 않습니다. 파일 하나가 읽기 · 파싱이라 디스패치 비용보다 훨씬 큽니다. */
            static constexpr uint32 kSerialFileThreshold = 8;

            /**
             * @brief XML 주석(`<!-- … -->`) 안인지를 글 앞에서부터 한 번만 훑어 답합니다. 묻는 자리는 부를 때마다 뒤로 간다.
             * @details 참조마다 앞쪽 전체를 `rfind( "<!--" )` 로 거슬러 훑으면 바이트 수 × 참조 수다. 판정은 그와 같다: 자리 앞(자리 포함)에서 시작한 마지막 여는 표지 뒤에 닫는 표지가 없으면 안이다.
             */
            struct XMLCommentTracker
            {
                size_t _scanned{ 0 }; ///< 이 자리 앞에서 시작하는 표지는 모두 보았다
                bool   _bInComment{ false };

                /** @brief @p position 까지 표지를 훑어 나아가고 그 자리가 주석 안이면 true 입니다. */
                bool advanceTo( string_view text, size_t position )
                {
                    while ( _scanned <= position )
                    {
                        const string_view marker = _bInComment ? string_view{ "-->" } : string_view{ "<!--" };
                        const size_t      found  = text.find( marker, _scanned );
                        if ( found == string_view::npos || found > position )
                        {
                            _scanned = position + 1;
                            break;
                        }
                        _bInComment = _bInComment == false;
                        _scanned    = found + marker.size();
                    }
                    return _bInComment;
                }
            };

            /**
             * @brief 참조가 적힌 XML 원소의 `name` 속성을 찾습니다. 원소마다 여는 태그를 앞으로 한 번만 읽으므로 글이 길거나 XML 이 아니어도(JSON · HLSL) 거슬러 훑지 않는다.
             * @details 엔진의 칸 훑기(`AssetReferenceFields::extract`)는 값이 적힌 속성 이름(`assetPath`)을 내고 원소의 `name` 은 내지 않아 여기서 읽는다.
             */
            struct XMLElementTracker
            {
                static constexpr string_view kNameAttribute = "name";

                size_t      _begin{ string_view::npos }; ///< 지금까지 본 마지막 `<`
                size_t      _end{ 0 };                   ///< 읽은 여는 태그에서 마지막 속성이 끝나는 자리. `_begin` 보다 크지 않으면 아직 읽지 않았다
                string_view _name;

                void open( size_t position )
                {
                    _begin = position;
                    _end   = 0;
                    _name  = {};
                }

                /** @brief @p offset 의 글이 지금 원소의 속성 값 안이면 그 원소의 `name` 값, 아니면 빈 글입니다. `name` 은 @p offset 앞에도 뒤에도 올 수 있다. */
                [[nodiscard]] string_view resolveName( string_view text, size_t offset )
                {
                    if ( _begin == string_view::npos )
                        return {};
                    if ( _end <= _begin )
                        readAttributes( text );
                    return offset < _end ? _name : string_view{};
                }

            private:
                static size_t skipSpace( string_view text, size_t position )
                {
                    while ( position < text.size() && CharUtil::isJSONSpace( text[position] ) )
                    {
                        ++position;
                    }
                    return position;
                }

                static size_t skipName( string_view text, size_t position )
                {
                    while ( position < text.size() && CharUtil::isXMLNameByte( text[position] ) )
                    {
                        ++position;
                    }
                    return position;
                }

                /** @brief 여는 태그의 `이름="값"` 을 차례로 읽습니다. 속성 꼴이 아닌 곳(태그 끝 · 깨진 글)에서 멈춘다. */
                void readAttributes( string_view text )
                {
                    size_t position = skipName( text, _begin + 1 );
                    _end            = position;
                    while ( true )
                    {
                        const size_t      nameBegin = skipSpace( text, position );
                        const size_t      nameEnd   = skipName( text, nameBegin );
                        const string_view name      = text.substr( nameBegin, nameEnd - nameBegin );
                        const size_t      equals    = skipSpace( text, nameEnd );
                        const bool        bAssigned = equals < text.size() && text[equals] == '=';
                        if ( name.empty() || bAssigned == false )
                            return;
                        const size_t quote   = skipSpace( text, equals + 1 );
                        const bool   bQuoted = quote < text.size() && ( text[quote] == '"' || text[quote] == '\'' );
                        const size_t close   = bQuoted ? text.find( text[quote], quote + 1 ) : string_view::npos;
                        if ( close == string_view::npos )
                            return;
                        if ( name == kNameAttribute )
                            _name = text.substr( quote + 1, close - quote - 1 );
                        position = close + 1;
                        _end     = position;
                    }
                }
            };

            /**
             * @brief @p offset 에서 시작하는 값이 `_base="` 칸의 값이면 true 입니다. 주석 안인지는 부르는 쪽이 본다.
             * @details 항목 상속의 `_base="game/x/items.xml#id"` 도 경로 글자가 `#` 에서 끊겨 파일만 대상이 된다.
             */
            static bool isBaseAttributeValue( string_view text, size_t offset )
            {
                const bool bAfterQuote = offset != 0 && ( text[offset - 1] == '"' || text[offset - 1] == '\'' );
                if ( bAfterQuote == false )
                    return false;
                const auto isSeparator = []( utf8 character )
                { return character == '=' || character == ' ' || character == '\t'; };
                const string_view name{ AssetXMLFormat::kBaseAttribute };
                size_t            end = offset - 1;
                while ( end > 0 && isSeparator( text[end - 1] ) )
                {
                    --end;
                }
                if ( end < name.size() || text.substr( end - name.size(), name.size() ) != name )
                    return false;
                return end == name.size() || AssetReferenceFields::isAssetIDChar( text[end - name.size() - 1] ) == false;
            }

            /** @brief @p offset 에 적힌 참조의 줄을 짓습니다. 주석에 적은 `_base` · 칸 이름은 세지 않는다. 참조 차례대로 부른다(두 추적기는 앞으로만 간다). */
            static EditorAssetLink makeLink( string&& target, uint32 line, string_view text, size_t offset, XMLCommentTracker& inoutComment, XMLElementTracker& inoutElement )
            {
                EditorAssetLink link;
                link._target = std::move( target );
                link._line   = line;
                if ( inoutComment.advanceTo( text, offset ) )
                    return link;
                link._bInlined = isBaseAttributeValue( text, offset );
                link._slotName = string( inoutElement.resolveName( text, offset ) );
                return link;
            }

            /** @brief 줄 하나의 id 와 도장을 접은 값입니다. */
            static uint64 computeEntryDigest( const string& assetID, const FileStat& fileStat )
            {
                return Hasher{}.add( assetID, TextCase::Exact ).add( fileStat._sizeBytes ).add( fileStat._writeTime ).finish();
            }

            /** @brief 색인의 열쇠(소문자 에셋 id)입니다. */
            static string makeKey( string_view displayPath ) { return PathUtil::normalizePath( displayPath ).str(); }

            /** @brief 원본 @p absPath 곁의 `.meta` 를 읽습니다. 없거나 읽지 못하면 false 입니다(정체성 없음 — 결함 알림은 `asset-ids` · `AssetIdentityScan` 가 한다). */
            static bool readMetaText( const AbsolutePath& absPath, string& outText ) { return FileUtil::readOptionalTextFile( AssetMeta::makePath( absPath ), outText ) == ReadResult::Read; }

            /**
             * @brief 파일 @p absPath 의 내용을 읽어 @p outContent 에 씁니다 — 정체성은 곁 `.meta`, 참조는 텍스트 에셋(@p bTextAsset)의 글에서.
             * @return 읽었으면 true 입니다(텍스트 에셋은 제 글, 원본은 곁 `.meta`. 지면 @p outContent 는 그대로).
             */
            static bool readContent( const AbsolutePath& absPath, const bool bTextAsset, EditorAssetContent& outContent )
            {
                string     text;
                string     metaText;
                const bool bMetaRead = readMetaText( absPath, metaText );
                const bool bRead     = bTextAsset ? FileUtil::readOptionalTextFile( absPath, text ) == ReadResult::Read : bMetaRead;
                if ( bRead )
                    outContent = EditorAssetIndexInternal::makeContent( bTextAsset ? &text : nullptr, bMetaRead ? &metaText : nullptr );
                return bRead;
            }

            /**
             * @brief 대상 @p targetID 를 적은 링크마다 @p visit( 참조자 id, 링크 )를 부릅니다 — 경로로 적은 참조와 GUID(@p guid)로 적은 참조 모두. 색인에 없는 대상이면 부르지 않는다.
             * @details `findReferrers`(목록) 와 `countReferrerFiles`(개수만, 프레임마다) 가 같은 걷기를 쓴다.
             */
            template <typename Visit>
            static void forEachReferrerLink( const EditorAssetIndexData& data, const string& targetID, const optional<AssetGUID>& guid, Visit&& visit )
            {
                if ( ContainerUtil::contains( data._mapEntry, targetID ) == false )
                    return;
                string arrKey[2] = { targetID, {} };
                if ( guid.has_value() )
                    arrKey[1] = AssetIndex::makeReferenceText( *guid );
                for ( const string& key : arrKey )
                {
                    const auto itReferrer = key.empty() ? data._mapReferrer.end() : data._mapReferrer.find( key );
                    if ( itReferrer == data._mapReferrer.end() )
                        continue;
                    for ( const string& referrerID : itReferrer->second )
                    {
                        const auto itEntry = data._mapEntry.find( referrerID );
                        if ( itEntry == data._mapEntry.end() )
                            continue;
                        for ( const EditorAssetLink& link : itEntry->second._listLink )
                        {
                            if ( link._target == key )
                                visit( referrerID, link );
                        }
                    }
                }
            }

            static EditorAssetReference makeReference( const string& referrerID, const string& targetID, const EditorAssetLink& link )
            {
                return EditorAssetReference{ referrerID, targetID, link._line, link._bInlined, AssetIndex::isReferenceText( link._target ), link._slotName };
            }

            static bool lessByReferrerLine( const EditorAssetReference& left, const EditorAssetReference& right )
            {
                if ( left._referrerPath != right._referrerPath )
                    return left._referrerPath < right._referrerPath;
                return left._line < right._line;
            }

            /** @brief 전체 스캔의 파일 하나입니다(목록 순서 — 표시 경로 순). */
            struct ScanFile
            {
                string   _displayPath;
                FileStat _fileStat{};
                FileStat _sidecarStat{};
            };

            /** @brief 파일 하나의 읽기 결과입니다 — 워커가 자기 칸에 쓰고 호출 스레드가 차례로 합친다. */
            struct FileRead
            {
                EditorAssetContent     _content;
                uint8                  _bTextAsset : 1; ///< 텍스트 에셋이다(나머지는 원본 — 곁 `.meta` 를 읽는다)
                uint8                  _bRead      : 1; ///< 내용을 얻었다(디스크 · 캐시). 목록 뒤에 사라진 파일은 아니다
                uint8                  _bCached    : 1; ///< 캐시에서 얻었다
                [[maybe_unused]] uint8 _reserved   : 5;

                FileRead()
                    : _bTextAsset{ SW_FALSE }
                    , _bRead{ SW_FALSE }
                    , _bCached{ SW_FALSE }
                    , _reserved{ 0 }
                {
                }
            };

            /** @brief 전체 스캔의 병렬 본문입니다. 파일마다 자기 칸에만 쓰므로 잠금이 없다. */
            struct ScanJob
            {
                AbsolutePath    _contentRoot;
                const ScanFile* _pFile{ nullptr };
                StopToken       _stopToken{};

                /** @brief 파일 @p index 의 글을 읽어 제 칸 @p outRead 에 씁니다(`parallelFor` 본문). 캐시가 채운 칸은 그대로 둡니다. */
                void operator()( uint32 index, FileRead& outRead ) const
                {
                    if ( outRead._bCached == SW_TRUE || _stopToken.isStopRequested() )
                        return; // 멈추면 결과는 불완전하니 부른 쪽이 신호를 다시 읽고 버린다
                    const AbsolutePath absPath = AssetPaths::joinContentPath( _contentRoot, _pFile[index]._displayPath );
                    // 목록을 모은 뒤 지워진 파일(에디터가 옮기는 중)은 읽지 않는다 — readTextFile 은 없는 파일을 오류로 남긴다.
                    const bool bText = outRead._bTextAsset == SW_TRUE;
                    const bool bRead = readContent( absPath, bText, outRead._content );
                    outRead._bRead   = bRead || bText == false ? SW_TRUE : SW_FALSE; // 원본은 `.meta` 가 없어도 정체성이 없는 파일로 안다
                }
            };

            /** @brief 훑기 캐시에 둘 바이트입니다 — 곁 서술의 도장(원본은 서술이 바뀌면 다시 읽는다) · 정체성 · 참조 줄. */
            [[nodiscard]] static vector<uint8> encodeContent( const FileStat& sidecarStat, const EditorAssetContent& content )
            {
                vector<uint8> bytes;
                ByteWriter    writer{ bytes };
                writer.writeUint64( sidecarStat._sizeBytes );
                writer.writeUint64( sidecarStat._writeTime );
                writer.writeString( content._guid.has_value() ? content._guid->toString() : string{} );
                writer.writeUint32( static_cast<uint32>( content._listLink.size() ) );
                for ( const EditorAssetLink& link : content._listLink )
                {
                    writer.writeString( link._target );
                    writer.writeUint32( link._line );
                    writer.writeUint8( link._bInlined ? uint8{ 1 } : uint8{ 0 } );
                    writer.writeString( link._slotName );
                }
                return bytes;
            }

            /** @brief `encodeContent` 의 짝입니다. 곁 서술의 도장이 다르거나 바이트가 그 꼴이 아니면 없음입니다. */
            [[nodiscard]] static optional<EditorAssetContent> decodeContent( const vector<uint8>& bytes, const FileStat& sidecarStat )
            {
                /** @brief 참조 줄 하나의 최소 바이트입니다(빈 글 길이 4 + 줄 4 + 깃발 1 + 빈 글 길이 4). */
                constexpr size_t   kMinLinkBytes = 13;
                ByteReader         reader{ bytes.data(), bytes.size() };
                const uint64       sidecarSize = reader.readUint64();
                const uint64       sidecarTime = reader.readUint64();
                const string       guidText    = reader.readString();
                EditorAssetContent content;
                const bool         bLinks     = reader.readCountedList( content._listLink, kMinLinkBytes, [&reader]( EditorAssetLink& outLink )
                {
                    outLink._target   = reader.readString();
                    outLink._line     = reader.readUint32();
                    outLink._bInlined = reader.readUint8() != 0;
                    outLink._slotName = reader.readString();
                } );
                const bool         bFullyRead = bLinks && reader.isFullyRead();
                if ( bFullyRead == false || FileStat{ sidecarSize, sidecarTime } != sidecarStat )
                    return nullopt;
                if ( guidText.empty() == false )
                {
                    content._guid = AssetGUID::tryParse( guidText );
                    if ( content._guid.has_value() == false )
                        return nullopt;
                }
                return content;
            }

            /**
             * @brief 파일의 글에서 줄의 내용을 뽑습니다. @p pText 는 텍스트 에셋의 글, @p pMetaText 는 원본 곁 `.meta` 의 글이고, 없으면 nullptr 입니다. 아무 스레드에서나 부른다.
             * @details 정체성은 곁의 `.meta` 에서 읽는다(`.meta` 는 목록의 파일이 아니다 — `EditorContentScan::isListedFile`).
             */
            static EditorAssetContent makeContent( const string* pText, const string* pMetaText, const vector<string>& listMountedDomain = {} )
            {
                EditorAssetContent content;
                if ( pText != nullptr )
                    EditorAssetIndex::extractLinks( *pText, content._listLink, listMountedDomain );
                if ( pMetaText != nullptr )
                    content._guid = AssetMeta::findGUID( *pMetaText ); // 엄격한 읽기 · 결함 알림은 `asset-ids` · `AssetIdentityScan` 가 한다
                return content;
            }
        };
    } // namespace

    EditorAssetIndex::EditorAssetIndex()
        : _data{}
        , _keyScratch{}
        , _bReady{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    bool EditorAssetIndex::isTextAsset( string_view path )
    {
        const string lowerPath = PathUtil::normalizePath( path ).str();
        // 자동화 시나리오는 텍스트지만 테스트 입력이라 참조자로 세지 않는다(세면 이름 바꾸기가 시나리오를 고쳐 쓴다).
        if ( StringUtil::endsWith( lowerPath, AutomationScenario::kExtension ) )
            return false;
        // 리다이렉트 표는 옛 id 와 새 id 를 적는 글이라 참조자가 아니다(엔진 규칙 `AssetReferenceFields::isReferrer` 와 같다).
        if ( AssetRedirect::isTable( lowerPath ) )
            return false;
        if ( ShaderSourceAsset::isRawSource( lowerPath ) )
            return true;
        return AssetReferenceFields::getLoaded( ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ) ).isTextAsset( lowerPath ); // 확장자 목록의 정본은 `_listTextExtension` 하나다
    }

    void EditorAssetIndex::extractLinks( string_view text, vector<EditorAssetLink>& outListLink, const vector<string>& listMountedDomain )
    {
        using Internal                         = EditorAssetIndexInternal;
        const vector<string>&       listDomain = AssetReferenceFields::getLoaded( ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ) ).getDomains();
        uint32                      line       = 1;
        size_t                      offset     = 0;
        Internal::XMLCommentTracker comment;
        Internal::XMLElementTracker element;
        while ( offset < text.size() )
        {
            if ( text[offset] == '\n' )
            {
                ++line;
                ++offset;
                continue;
            }
            if ( text[offset] == '<' )
                element.open( offset );
            // 참조는 글자 경계에서만 시작한다 — `mygame/x` 의 `game/x` 를 세지 않게.
            const bool        bAtBoundary = offset == 0 || AssetReferenceFields::isAssetIDChar( text[offset - 1] ) == false;
            const string_view rest        = text.substr( offset );
            if ( bAtBoundary && AssetIndex::isReferenceText( rest ) )
            {
                const string_view         token = AssetReferenceFields::takeReferenceToken( rest );
                const optional<AssetGUID> guid  = AssetIndex::parseReferenceText( token );
                if ( guid.has_value() )
                {
                    outListLink.push_back( Internal::makeLink( AssetIndex::makeReferenceText( *guid ), line, text, offset, comment, element ) );
                    offset += token.size();
                    continue;
                }
            }
            const bool bDomainPath = bAtBoundary && ( AssetReferenceFields::startsWithDomain( rest, listDomain ) || AssetReferenceFields::startsWithDomain( rest, listMountedDomain ) );
            if ( bDomainPath == false )
            {
                ++offset;
                continue;
            }
            size_t endOffset = offset;
            while ( endOffset < text.size() && AssetReferenceFields::isAssetIDChar( text[endOffset] ) )
            {
                ++endOffset;
            }
            outListLink.push_back( Internal::makeLink( PathUtil::normalizePath( text.substr( offset, endOffset - offset ) ).str(), line, text, offset, comment, element ) );
            offset = endOffset;
        }
    }

    void EditorAssetIndex::removeEntry( EditorAssetIndexData& inoutData, const string& assetID )
    {
        const auto itEntry = inoutData._mapEntry.find( assetID );
        if ( itEntry != inoutData._mapEntry.end() )
        {
            for ( const EditorAssetLink& link : itEntry->second._listLink )
            {
                const auto itReferrer = inoutData._mapReferrer.find( link._target );
                if ( itReferrer == inoutData._mapReferrer.end() )
                    continue; // 같은 대상을 두 번 적은 파일 — 앞 줄이 이미 뺐다
                VectorUtil::removeIf( itReferrer->second, [&assetID]( const string& referrer )
                { return referrer == assetID; } );
                if ( itReferrer->second.empty() )
                    inoutData._mapReferrer.erase( itReferrer );
            }
            inoutData._mapEntry.erase( itEntry );
        }
        // 정체성 줄 — GUID 쪽은 이 경로만 뺀다(옮긴 새 자리 · 같은 GUID 를 든 복사본은 남는다).
        const auto itGUID = inoutData._mapPathToGUID.find( assetID );
        if ( itGUID == inoutData._mapPathToGUID.end() )
            return;
        const auto itPath = inoutData._mapGUIDToPath.find( itGUID->second );
        if ( itPath != inoutData._mapGUIDToPath.end() )
        {
            VectorUtil::removeValue( itPath->second, assetID );
            if ( itPath->second.empty() )
                inoutData._mapGUIDToPath.erase( itPath );
        }
        inoutData._mapPathToGUID.erase( itGUID );
    }

    void EditorAssetIndex::insertEntry( EditorAssetIndexData& inoutData, string_view displayPath, const FileStat& fileStat, EditorAssetContent&& content )
    {
        const string assetID = EditorAssetIndexInternal::makeKey( displayPath );
        removeEntry( inoutData, assetID );
        EditorAssetEntry& entry = inoutData._mapEntry[assetID];
        entry._displayPath      = string( displayPath );
        entry._fileStat         = fileStat;
        entry._listLink         = std::move( content._listLink );
        for ( const EditorAssetLink& link : entry._listLink )
        {
            vector<string>& listReferrer = inoutData._mapReferrer[link._target];
            if ( listReferrer.empty() || listReferrer.back() != assetID ) // 이 파일의 줄은 방금 넣은 것이 맨 뒤다 — 같은 대상을 여러 번 적어도 한 번만
                listReferrer.push_back( assetID );
        }
        if ( content._guid.has_value() )
        {
            inoutData._mapPathToGUID.insert_or_assign( assetID, *content._guid ); // AssetGUID 는 기본 생성이 없다(무효 GUID 는 optional 로만) — operator[] 대신
            inoutData._mapGUIDToPath[*content._guid].push_back( assetID );        // 이 경로의 옛 줄은 위 removeEntry 가 뺐다
        }
    }

    void EditorAssetIndex::readFromDisk( const AbsolutePath& contentRoot, string_view displayPath, const EditorAssetIndexChangeRequest* pKnown, vector<EditorAssetIndexChange>& outListChange )
    {
        const AbsolutePath     absPath = AssetPaths::joinContentPath( contentRoot, displayPath );
        EditorAssetIndexChange change{};
        change._displayPath = string( displayPath );
        if ( FileUtil::tryGetFileStat( absPath, change._fileStat ) == false )
        {
            change._bGone = SW_TRUE;
            outListChange.push_back( std::move( change ) );
            return;
        }
        const bool bKnownFile = pKnown != nullptr && pKnown->_bKnown;
        const bool bUnchanged = bKnownFile && pKnown->_knownStat == change._fileStat && pKnown->_knownDisplayPath == displayPath;
        if ( bUnchanged )
            return; // 크기 · 시각 · 표기가 같다 — 열지 않는다
        // 읽지 못한 글은 참조가 없는 것과 같다. isTextAsset 은 안에서 소문자 경로로 다듬는다.
        (void)EditorAssetIndexInternal::readContent( absPath, isTextAsset( displayPath ), change._content );
        outListChange.push_back( std::move( change ) );
    }

    void EditorAssetIndex::scan( const AbsolutePath& contentRoot, const AbsolutePath& scratchFolder, EditorAssetIndexData& outData, TaskSubsystem* pTaskManager, const StopToken& stopToken, AssetScanCache* pCache )
    {
        using Internal = EditorAssetIndexInternal;
        const Stopwatch stopwatch;
        outData = EditorAssetIndexData{};
        vector<EditorContentScan::File> listFile;
        // `.meta` 는 목록의 파일이 아니다(EditorContentScan::isListedFile — 한 파일 갱신과 같은 규칙). 작업 도메인(시나리오 사본)은 실행 뿌리 아래라 따로 훑는다.
        // 임포트 원본(도메인 폴더의 `raw/`)도 든다 — 원본도 참조 찾기 · 빠른 열기 · 에셋 선택기에 보인다.
        if ( contentRoot.empty() || EditorContentScan::collectTreeFiles( contentRoot, scratchFolder, listFile, stopToken ) == false )
            return;

        vector<Internal::ScanFile> listScan;
        listScan.reserve( listFile.size() );
        for ( const EditorContentScan::File& file : listFile )
        {
            string displayPath = AssetPaths::toContentAssetID( contentRoot, file._path );
            if ( displayPath.empty() == false )
                listScan.push_back( Internal::ScanFile{ std::move( displayPath ), file._fileStat, file._sidecarStat } );
        }
        // 같은 GUID 를 든 두 파일(복사본)의 승자가 실행마다 같게 — 파일 순서로 합친다
        VectorUtil::sort( listScan, []( const Internal::ScanFile& left, const Internal::ScanFile& right )
        { return left._displayPath < right._displayPath; } );

        const uint32               fileCount = static_cast<uint32>( listScan.size() );
        vector<Internal::FileRead> listRead( fileCount );
        for ( uint32 fileIndex = 0; fileIndex < fileCount; ++fileIndex )
        {
            const Internal::ScanFile& file = listScan[fileIndex];
            Internal::FileRead&       read = listRead[fileIndex];
            read._bTextAsset               = isTextAsset( file._displayPath ) ? SW_TRUE : SW_FALSE;
            const vector<uint8>* pCached   = pCache != nullptr ? pCache->find( file._displayPath, file._fileStat ) : nullptr;
            if ( pCached == nullptr )
                continue;
            optional<EditorAssetContent> content = Internal::decodeContent( *pCached, file._sidecarStat );
            if ( content.has_value() == false )
                continue; // 곁 서술이 바뀌었다 — 다시 읽어 줄을 새로 적는다
            read._content = std::move( *content );
            read._bRead   = SW_TRUE;
            read._bCached = SW_TRUE;
        }
        Internal::ScanJob job{};
        job._contentRoot = contentRoot;
        job._pFile       = listScan.data();
        job._stopToken   = stopToken;
        // 호출 스레드가 워커여도 된다: `parallelFor` 은 호출 스레드가 첫 청크부터 직접 돌고, 합류를 기다리는 동안 다른 일을 돕는다. 작업 시스템이 없으면 이 스레드가 차례로 돈다.
        TaskSubsystem::parallelFor( pTaskManager, span<Internal::FileRead>( listRead ), ParallelSchedule::serialBelow( Internal::kSerialFileThreshold ), job );

        outData._mapEntry.reserve( fileCount );
        for ( uint32 fileIndex = 0; fileIndex < fileCount; ++fileIndex )
        {
            const Internal::ScanFile& file = listScan[fileIndex];
            Internal::FileRead&       read = listRead[fileIndex];
            if ( read._bTextAsset == SW_TRUE && read._bRead == SW_TRUE )
                ++outData._scannedFileCount;
            // 읽는 동안 멈춘 스캔의 칸은 비어 있다 — 캐시에 빈 줄을 적지 않는다. 작업 도메인은 실행마다 새 사본이고, 막 쓴 서술은 도장으로 가릴 수 없다(파일 자신의 도장은 `record` 가 본다).
            const bool bNewRow = pCache != nullptr && read._bRead == SW_TRUE && read._bCached == SW_FALSE && ContentHash::isStatStable( file._sidecarStat );
            if ( bNewRow && AssetPaths::isScratchAssetID( file._displayPath ) == false )
                pCache->record( file._displayPath, file._fileStat, Internal::encodeContent( file._sidecarStat, read._content ) );
            insertEntry( outData, file._displayPath, file._fileStat, std::move( read._content ) );
        }
        outData._scanTime = stopwatch.getElapsed();
    }

    void EditorAssetIndex::assign( EditorAssetIndexData&& data )
    {
        _data   = std::move( data );
        _bReady = SW_TRUE;
    }

    void EditorAssetIndex::applyChanges( const AbsolutePath& contentRoot, const vector<string>& listChangedID )
    {
        vector<EditorAssetIndexChangeRequest> listRequest;
        makeChangeRequests( listChangedID, listRequest );
        vector<EditorAssetIndexChange> listChange;
        readChanges( contentRoot, listRequest, listChange );
        applyReadChanges( std::move( listChange ) );
    }

    void EditorAssetIndex::makeChangeRequests( const vector<string>& listChangedID, vector<EditorAssetIndexChangeRequest>& outListRequest ) const
    {
        outListRequest.clear();
        outListRequest.reserve( listChangedID.size() );
        for ( const string& changed : listChangedID )
        {
            EditorAssetIndexChangeRequest request{};
            request._displayPath = PathUtil::normalizeSeparators( changed );
            const string assetID = EditorAssetIndexInternal::makeKey( request._displayPath );
            const auto   itEntry = _data._mapEntry.find( assetID );
            if ( itEntry != _data._mapEntry.end() )
            {
                request._bKnown           = SW_TRUE;
                request._knownStat        = itEntry->second._fileStat;
                request._knownDisplayPath = itEntry->second._displayPath;
            }
            // `.meta` 가 바뀌면 원본을 다시 읽는다 — 색인이 원본을 알 때만(목록 밖의 원본은 줄이 없다).
            if ( AssetMeta::isSidecarPath( assetID ) )
                request._bSourceKnown = ContainerUtil::contains( _data._mapEntry, string( AssetMeta::getSourcePath( assetID ) ) ) ? SW_TRUE : SW_FALSE;
            outListRequest.push_back( std::move( request ) );
        }
    }

    void EditorAssetIndex::readChanges( const AbsolutePath& contentRoot, const vector<EditorAssetIndexChangeRequest>& listRequest, vector<EditorAssetIndexChange>& outListChange )
    {
        for ( const EditorAssetIndexChangeRequest& request : listRequest )
        {
            const string&      displayPath = request._displayPath;
            const AbsolutePath absPath     = AssetPaths::joinContentPath( contentRoot, displayPath );
            if ( FileUtil::isFolder( absPath ) )
            {
                // 폴더가 생겼다(옮겨 왔다) — 그 아래 파일을 하나씩 넣는다. `.meta` 는 전체 훑기와 같은 규칙으로 빠진다(EditorContentScan).
                vector<AbsolutePath> listFile;
                (void)EditorContentScan::collectFiles( absPath, "", listFile, ScanDepth::Recursive );
                for ( const AbsolutePath& filePath : listFile )
                {
                    const string fileDisplayPath = AssetPaths::toContentAssetID( contentRoot, filePath.str() );
                    if ( fileDisplayPath.empty() == false )
                        readFromDisk( contentRoot, fileDisplayPath, nullptr, outListChange );
                }
                continue;
            }
            if ( EditorContentScan::isListedFile( displayPath ) == false )
            {
                // `.meta` 가 바뀌었으면 그 원본의 정체성만 다시 읽는다(원본의 크기 · 시각은 그대로라 억지로).
                if ( AssetMeta::isSidecarPath( displayPath ) && request._bSourceKnown )
                {
                    const string sourceDisplayPath( AssetMeta::getSourcePath( displayPath ) );
                    if ( EditorContentScan::isListedFile( sourceDisplayPath ) )
                        readFromDisk( contentRoot, sourceDisplayPath, nullptr, outListChange );
                }
                continue;
            }
            readFromDisk( contentRoot, displayPath, &request, outListChange ); // 없으면 사라진 줄 — 모르는 이름이면 사라진 폴더다(넣을 때 가린다)
        }
    }

    void EditorAssetIndex::applyReadChanges( vector<EditorAssetIndexChange> listChange )
    {
        for ( EditorAssetIndexChange& change : listChange )
        {
            if ( change._bGone == SW_FALSE )
            {
                insertEntry( _data, change._displayPath, change._fileStat, std::move( change._content ) );
                continue;
            }
            const string assetID = EditorAssetIndexInternal::makeKey( change._displayPath );
            if ( ContainerUtil::contains( _data._mapEntry, assetID ) )
            {
                removeEntry( _data, assetID );
                continue;
            }
            // 모르는 이름이 없다 — 사라진 폴더다. 그 아래 줄을 모두 뺀다(폴더 하나라 전체를 한 번 훑는다).
            vector<string> listRemoved;
            for ( const auto& [entryID, entry] : _data._mapEntry )
            {
                if ( AssetPaths::isUnderDomain( entryID, assetID ) )
                    listRemoved.push_back( entryID );
            }
            for ( const string& removedID : listRemoved )
            {
                removeEntry( _data, removedID );
            }
        }
    }

    void EditorAssetIndex::applyText( string_view assetID, string_view text, const FileStat& fileStat )
    {
        const string displayPath = PathUtil::normalizeSeparators( assetID );
        const string copy{ text };
        // 붙인 디스크 도메인(테스트 · 도구)의 글도 넣으므로 그 도메인 이름을 참조 앞머리로 함께 본다 — 이 함수는 에디터 스레드에서만 부른다.
        vector<string> listMountedDomain;
        editor::EditorSubsystem::getSubsystem<AssetPaths>().collectMountedDiskDomains( listMountedDomain );
        EditorAssetContent content = EditorAssetIndexInternal::makeContent( isTextAsset( displayPath ) ? &copy : nullptr, nullptr, listMountedDomain );
        content._guid              = findGUID( displayPath ); // 글만 바뀐다 — 정체성은 곁 `.meta` 의 것이라 있던 값을 지킨다
        insertEntry( _data, displayPath, fileStat, std::move( content ) );
    }

    const EditorAssetEntry* EditorAssetIndex::find( string_view assetID ) const
    {
        PathUtil::normalizePathInto( assetID, _keyScratch );
        const auto itEntry = _data._mapEntry.find( _keyScratch );
        return itEntry == _data._mapEntry.end() ? nullptr : &itEntry->second;
    }

    optional<string> EditorAssetIndex::findPath( const AssetGUID& guid ) const
    {
        const auto itPath = _data._mapGUIDToPath.find( guid );
        if ( itPath == _data._mapGUIDToPath.end() )
            return AssetIndex::resolve( guid ); // 임포트 산출물은 파일에 정체성이 없다 — 줄은 런타임 색인이 원본에서 만든다
        return itPath->second.front();
    }

    optional<AssetGUID> EditorAssetIndex::findGUID( string_view assetID ) const
    {
        PathUtil::normalizePathInto( assetID, _keyScratch );
        const auto itGUID = _data._mapPathToGUID.find( _keyScratch );
        if ( itGUID == _data._mapPathToGUID.end() )
            return AssetIndex::resolveGUID( assetID ); // 임포트 산출물(위와 같다)
        return itGUID->second;
    }

    void EditorAssetIndex::findReferrers( string_view targetPath, vector<EditorAssetReference>& outListReference ) const
    {
        outListReference.clear();
        const string targetID = PathUtil::normalizePath( targetPath ).str();
        EditorAssetIndexInternal::forEachReferrerLink( _data, targetID, findGUID( targetID ), [&outListReference, &targetID]( const string& referrerID, const EditorAssetLink& link )
        { outListReference.push_back( EditorAssetIndexInternal::makeReference( referrerID, targetID, link ) ); } );
        VectorUtil::sort( outListReference, &EditorAssetIndexInternal::lessByReferrerLine );
    }

    void EditorAssetIndex::findDependencies( string_view referrerPath, vector<EditorAssetReference>& outListReference ) const
    {
        outListReference.clear();
        const string referrerID = PathUtil::normalizePath( referrerPath ).str();
        const auto   itEntry    = _data._mapEntry.find( referrerID );
        if ( itEntry == _data._mapEntry.end() )
            return;
        for ( const EditorAssetLink& link : itEntry->second._listLink )
        {
            string targetID = link._target;
            if ( AssetIndex::isReferenceText( targetID ) )
            {
                const optional<AssetGUID> guid = AssetIndex::parseReferenceText( targetID );
                const optional<string>    path = guid.has_value() ? findPath( *guid ) : nullopt;
                if ( path.has_value() == false )
                    continue; // 이 트리에 없는 정체성 — 대상 없음
                targetID = *path;
            }
            if ( ContainerUtil::contains( _data._mapEntry, targetID ) )
                outListReference.push_back( EditorAssetIndexInternal::makeReference( referrerID, targetID, link ) );
        }
    }

    uint32 EditorAssetIndex::countReferrerFiles( string_view targetPath ) const
    {
        // 삭제 확인 창이 열린 동안 프레임마다 부른다 — 참조 목록을 만들고 정렬하지 않고 참조자 id 만 모은다.
        unordered_set<string_view> uniqueReferrer;
        const string               targetID = PathUtil::normalizePath( targetPath ).str();
        EditorAssetIndexInternal::forEachReferrerLink( _data, targetID, findGUID( targetID ), [&uniqueReferrer]( const string& referrerID, const EditorAssetLink& )
        { uniqueReferrer.insert( referrerID ); } );
        return static_cast<uint32>( uniqueReferrer.size() );
    }

    uint64 EditorAssetIndex::computeDependencyDigest( string_view assetID ) const
    {
        // 0 번이 자신이고 나머지는 사슬로 적은 대상이다. 방문 집합이 같은 대상을 두 번 넣지 않고 순환에서도 끝나게 한다.
        vector<string>               listNode{ PathUtil::normalizePath( assetID ).str() };
        unordered_set<string>        uniqueNode;
        vector<EditorAssetReference> listReference;
        Hasher                       hasher;
        uniqueNode.insert( listNode[0] );
        for ( size_t cursor = 0; cursor < listNode.size(); ++cursor )
        {
            const auto itEntry = _data._mapEntry.find( listNode[cursor] );
            if ( itEntry == _data._mapEntry.end() )
                continue;
            hasher.add( EditorAssetIndexInternal::computeEntryDigest( itEntry->first, itEntry->second._fileStat ) );
            findDependencies( listNode[cursor], listReference );
            for ( const EditorAssetReference& reference : listReference )
            {
                if ( uniqueNode.insert( reference._targetPath ).second )
                    listNode.push_back( reference._targetPath );
            }
        }
        return hasher.finish();
    }

    void EditorAssetIndex::collectDisplayPaths( vector<string>& outListPath ) const
    {
        outListPath.clear();
        outListPath.reserve( _data._mapEntry.size() );
        for ( const auto& [assetID, entry] : _data._mapEntry )
        {
            outListPath.push_back( entry._displayPath );
        }
        VectorUtil::sort( outListPath );
    }

    optional<EditorAssetIndexData> EditorAssetIndexScanInput::scan( const EditorAssetIndexScanInput& input, const StopToken& stopToken )
    {
        EditorAssetIndexData data{};
        // 에디터를 열 때마다 모든 글 에셋 · `.meta` 를 다시 읽지 않는다(언리얼 AssetIndex 캐시 · Godot `filesystem_cache`).
        AssetScanCache       cache{ EditorAssetIndex::kScanPayloadVersion };
        const AbsolutePath   cachePath = AssetScanCache::makeLocalPath( "EditorAssetIndex.bin" );
        const expected<void> loaded    = cache.load( cachePath );
        if ( loaded.has_value() == false )
            SW_LOG_INFO_ID( "EditorAssetIndex.ScanCacheDropped", "%# - reading every asset", loaded.error() );
        EditorAssetIndex::scan( input._contentRoot, AssetPaths::getScratchFolderPath(), data, input._pTaskManager, stopToken, &cache );
        if ( stopToken.isStopRequested() )
            return nullopt; // 종료가 시작돼 스캔이 중간에 멈췄다 — 불완전한 색인 · 캐시를 싣지 않는다
        const expected<void> saved = cache.save( cachePath );
        if ( saved.has_value() == false )
            SW_LOG_INFO_ID( "EditorAssetIndex.ScanCacheNotSaved", "%# - the next start reads again", saved.error() );
        return data;
    }

    optional<vector<EditorAssetIndexChange>> EditorAssetIndexChangeInput::read( const EditorAssetIndexChangeInput& input, const StopToken& /*stopToken*/ )
    {
        optional<vector<EditorAssetIndexChange>> listChange{ std::in_place };
        EditorAssetIndex::readChanges( input._contentRoot, input._listRequest, *listChange );
        return listChange;
    }

    bool EditorAssetIndex::planDependents( string_view changedID, AssetInlinesReferencesFunction pfnInlinesReferences, vector<string>& outListOrder ) const
    {
        outListOrder.clear();
        // 0 번이 바뀐 에셋이고, 나머지는 그것을 (사슬로) 펼쳐 넣는 참조자다. 방문 집합이 같은 참조자를 두 번 넣지 않고 순환에서도 끝나게 한다.
        vector<string>                listNode{ PathUtil::normalizePath( changedID ).str() };
        unordered_map<string, uint32> mapNodeIndex{
            { listNode[0], 0u }
        };
        vector<EditorAssetReference> listReference;
        for ( size_t cursor = 0; cursor < listNode.size(); ++cursor )
        {
            findReferrers( listNode[cursor], listReference );
            for ( const EditorAssetReference& reference : listReference )
            {
                const bool bNewReferrer = reference._bInlined && ContainerUtil::contains( mapNodeIndex, reference._referrerPath ) == false;
                if ( bNewReferrer == false || pfnInlinesReferences( reference._referrerPath ) == false )
                    continue;
                mapNodeIndex.emplace( reference._referrerPath, static_cast<uint32>( listNode.size() ) );
                listNode.push_back( reference._referrerPath );
            }
        }
        if ( listNode.size() == 1 )
            return true;

        // 노드마다 집합 안에서 그것이 펼쳐 넣는 대상이 먼저 온다. 바뀐 에셋 자신의 의존도 넣어야 그것을 거쳐 도는 순환이 드러난다.
        DependencyGraph graph{ static_cast<uint32>( listNode.size() ) };
        for ( uint32 nodeIndex = 0; nodeIndex < listNode.size(); ++nodeIndex )
        {
            findDependencies( listNode[nodeIndex], listReference );
            for ( const EditorAssetReference& reference : listReference )
            {
                const auto itTarget   = mapNodeIndex.find( reference._targetPath );
                const bool bOtherNode = reference._bInlined && itTarget != mapNodeIndex.end() && itTarget->second != nodeIndex;
                if ( bOtherNode == false || VectorUtil::contains( graph.getDependencies( nodeIndex ), itTarget->second ) )
                    continue;
                graph.addDependency( nodeIndex, itTarget->second );
            }
        }

        vector<string_view> listName;
        listName.reserve( listNode.size() );
        for ( const string& node : listNode )
        {
            listName.push_back( node );
        }
        const DependencyGraph::Order order = graph.sortByName( listName );
        if ( order.isSorted() == false )
        {
            string cycleText;
            for ( const uint32 nodeIndex : order._listCycle )
            {
                cycleText += cycleText.empty() ? "" : " -> ";
                cycleText += listNode[nodeIndex];
            }
            SW_LOG_ERROR_ID( "AssetReloadCascade.ReferenceCycle", "Asset references loop (%#) - assets that inline %# are not reloaded", cycleText.c_str(), listNode[0].c_str() );
            return false;
        }

        outListOrder.reserve( order._listOrder.size() - 1 );
        for ( const uint32 nodeIndex : order._listOrder )
        {
            if ( nodeIndex != 0 )
                outListOrder.push_back( listNode[nodeIndex] );
        }
        return true;
    }
} // namespace sw::editor
