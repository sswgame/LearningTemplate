/**
 * @file LayoutBitReport.h
 * @brief 스키마로 쓴 객체 하나의 비트를 칸마다 나눠 셉니다. 테스트(`Test/`)만 include 한다.
 * @details 크기 식을 따로 두지 않는다 — 앞 k 칸만 든 스키마로 운영 인코더를 돌려 k + 1 칸과의 차이를 그 칸의 비트로 삼는다. 인코딩을 바꾸면 표도 따라 바뀐다.
 *          다른 형식의 스키마를 쓰는 칸은 그 형식의 칸까지 내려가고, 펼친 중첩 형식(같은 헤더)과 목록은 한 줄이다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/Layout/LayoutFieldDesc.h"
#include "Engine/Data/Serialization/Layout/ReplicatedLayout.h"

#include "Foundation/Reflection/TypeInfo.h"

#include "Framework/TestCaseRegistration.h"

namespace sw::test
{
    struct LayoutBitReport
    {
        struct Row
        {
            string _path{}; ///< 바깥 칸부터 `.` 으로 이은 이름
            int32  _bitCount{ 0 };
        };

        vector<Row> _listRow{}; ///< 선언 순서

        /** @brief @p object 를 @p schema 로 쓴 비트를 칸마다 셉니다. 레이아웃 스키마 · 복제 스키마 모두 된다. */
        template <typename T>
        static LayoutBitReport make( const LayoutSchema& schema, const T& object )
        {
            LayoutBitReport report;
            report.append( schema, &object, string{} );
            SW_EXPECT_EQUAL( measureBits( schema, schema._fieldCount, &object ), report.computeTotalBits( {} ) ); // 줄의 합이 통째로 쓴 비트와 같다
            return report;
        }

        /** @brief 이름이 @p prefix 로 시작하는 줄의 비트 합입니다. 빈 글이면 전체입니다. */
        int32 computeTotalBits( string_view prefix ) const
        {
            int32 bitCount = 0;
            for ( const Row& row : _listRow )
            {
                bitCount += string_view{ row._path }.substr( 0, prefix.size() ) == prefix ? row._bitCount : 0;
            }
            return bitCount;
        }

        /** @brief 칸별 표를 로그로 냅니다. */
        void log( const utf8* pTitle ) const
        {
            for ( const Row& row : _listRow )
            {
                SW_LOG_INFO_ID( "LayoutBitReport.Row", "%# %#: %# bits", pTitle, row._path.c_str(), row._bitCount );
            }
            SW_LOG_INFO_ID( "LayoutBitReport.Total", "%# total: %# bits", pTitle, computeTotalBits( {} ) );
        }

    private:
        /** @brief 앞 @p fieldCount 칸만 쓴 비트 수입니다. 쓰지 못하는 값이면 확인이 진다. */
        static int32 measureBits( const LayoutSchema& schema, uint32 fieldCount, const void* pObject )
        {
            const LayoutSchema prefix{ schema._pField, fieldCount, schema._pCanonical, schema._pDependency, schema._dependencyCount, schema._pBaseCast, nullptr, nullptr };
            BitWriter          writer;
            SW_EXPECT_TRUE( ReplicatedLayout::writeFull( prefix, *static_cast<const uint8*>( pObject ), writer ) ); // 주소만 넘긴다 — 칸은 스키마의 오프셋으로 읽는다
            return writer.getBitCount();
        }

        /** @brief 정규 문자열의 최상위 칸 이름을 선언 순서로 모읍니다(`…|F=이름:형식…|`). 펼친 중첩 형식의 칸은 중괄호 안이라 빠진다. */
        static vector<string> collectFieldNames( const LayoutSchema& schema )
        {
            constexpr string_view kFieldHead = "F=";
            StringSplitParams     params;
            params._bracketPairs = "{}";
            vector<string> listName;
            for ( const string_view part : StringUtil::split( schema._pCanonical, "|", params ) )
            {
                if ( part.substr( 0, kFieldHead.size() ) == kFieldHead )
                    listName.emplace_back( part.substr( kFieldHead.size(), part.find( ':' ) - kFieldHead.size() ) );
            }
            return listName;
        }

        void append( const LayoutSchema& schema, const void* pObject, const string& pathHead )
        {
            const vector<string> listName = collectFieldNames( schema );
            SW_REQUIRE_EQUAL( static_cast<size_t>( schema._fieldCount ), listName.size() );
            SW_EXPECT_TRUE( schema._pBaseCast == nullptr ); // 기반 형식의 칸은 줄로 나누지 않는다
            int32 previousBits = measureBits( schema, 0, pObject );
            for ( uint32 fieldIndex = 0; fieldIndex < schema._fieldCount; ++fieldIndex )
            {
                const LayoutFieldDesc& desc     = schema._pField[fieldIndex];
                const int32            bitCount = measureBits( schema, fieldIndex + 1, pObject );
                string                 path     = pathHead;
                path += listName[fieldIndex];
                if ( desc._type == LayoutFieldType::Dependency && desc._dependencyIndex != LayoutFieldDesc::kSelfDependency )
                {
                    const LayoutSchema::Dependency& dependency = schema._pDependency[desc._dependencyIndex];
                    const TypeInfo* const           pType      = dependency._cache.find( dependency._fullyQualifiedName );
                    SW_REQUIRE_NOT_NULL( pType );
                    path += ".";
                    append( *static_cast<const LayoutSchema*>( pType->_pLayoutSchema ), static_cast<const uint8*>( pObject ) + desc._offset, path );
                }
                else
                {
                    _listRow.push_back( Row{ path, bitCount - previousBits } );
                }
                previousBits = bitCount;
            }
        }
    };
} // namespace sw::test
