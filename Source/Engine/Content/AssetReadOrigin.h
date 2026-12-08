/**
 * @file AssetReadOrigin.h
 * @brief 에셋을 실제로 읽은 자리(`AssetReadOrigin`)입니다. 낱개 파일(디스크 경로)과 팩 항목(팩 파일 + 항목 경로)을 가른다.
 * @details 에셋 id 하나가 구성에 따라 낱개 파일에서도 팩에서도 읽힌다. 두 자리를 한 글(`[팩]:항목`)로 내보내면 받는 쪽이 경로인지 이름인지 모른 채
 *          파일 이름을 떼거나 경로로 다시 연다. 상용 엔진: 언리얼 `FPackagePath` 가 출처(디스크 · 팩)를 함께 든다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Path/DiskPath.h"

namespace sw
{
    /**
     * @class AssetReadOrigin
     * @brief 읽은 자리 하나입니다. 기본값은 아직 읽지 않은 빈 값이다. 팩 항목은 항목 경로가 비지 않는다.
     */
    class AssetReadOrigin
    {
    public:
        AssetReadOrigin() = default;

        /** @brief 디스크의 낱개 파일 @p filePath 에서 읽었습니다. */
        [[nodiscard]] static AssetReadOrigin makeLooseFile( const DiskPath& filePath ) { return AssetReadOrigin{ filePath, string{} }; }
        /**
         * @brief 팩 파일 @p packFilePath 의 항목 @p entryPath(전체 가상 경로)에서 읽었습니다. 둘 중 하나라도 비면 계약 위반으로 멈춘다.
         * @details 빈 항목은 낱개 파일처럼(`isPackEntry` 가 false), 빈 팩 경로는 "읽지 않음"(`empty`)이면서 팩 항목으로 보인다 — 두 칸이 모두 있어야 팩 항목이다.
         */
        [[nodiscard]] static AssetReadOrigin makePackEntry( const DiskPath& packFilePath, string_view entryPath )
        {
            if ( packFilePath.empty() || entryPath.empty() )
                internal::reportContractViolation( "AssetReadOrigin::makePackEntry needs a pack file and an entry path" );
            return AssetReadOrigin{ packFilePath, string( entryPath ) };
        }

        /** @brief 아직 읽지 않았으면 true 입니다. */
        [[nodiscard]] bool empty() const { return _filePath.empty(); }
        /** @brief 팩 항목에서 읽었으면 true 입니다. */
        [[nodiscard]] bool isPackEntry() const { return _entryPath.empty() == false; }
        /** @brief 낱개 파일이면 그 파일, 팩 항목이면 그 항목을 담은 팩 파일입니다. */
        [[nodiscard]] const DiskPath& getFilePath() const { return _filePath; }
        /** @brief 팩 항목의 전체 가상 경로입니다. 낱개 파일이면 빈 글이다. */
        [[nodiscard]] const string& getEntryPath() const { return _entryPath; }
        /** @brief 읽은 것 자신의 경로입니다(팩 항목이면 항목 경로, 낱개 파일이면 파일 경로). 파일 이름 · 확장자는 이 글에서 뗀다. */
        [[nodiscard]] string_view getItemPath() const { return isPackEntry() ? string_view( _entryPath ) : string_view( _filePath.str() ); }

        /** @brief 로그 · 파싱 오류에 적는 이름입니다. 낱개 파일은 경로, 팩 항목은 `[<팩 파일 이름>]:<항목 경로>` 다. 다시 가르지 않는다. */
        [[nodiscard]] string toString() const
        {
            if ( isPackEntry() == false )
                return _filePath.str();
            const string_view packPath = _filePath.str();
            const size_t      slash    = packPath.rfind( '/' );
            const string_view packName = slash == string_view::npos ? packPath : packPath.substr( slash + 1 );
            string            line{ "[" };
            line.append( packName.data(), packName.size() );
            line.append( "]:" );
            line.append( _entryPath.data(), _entryPath.size() );
            return line;
        }

    private:
        AssetReadOrigin( DiskPath filePath, string entryPath )
            : _filePath{ std::move( filePath ) }
            , _entryPath{ std::move( entryPath ) }
        {
        }

    private:
        DiskPath _filePath;
        string   _entryPath;
    };
} // namespace sw
