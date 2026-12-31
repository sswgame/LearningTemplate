#include "pch.h"

#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Compose/AssetSaveUtil.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Serializer/StrictReadResult.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    bool ReflectedXMLFile::loadDescInternal( const AssetID& assetID, void* pDesc, const TypeInfo* pTypeInfo, const ReflectedXMLReadParams& params )
    {
        // 낱개 파일 허용 정책은 `AssetIO` 한 곳이 본다 — 실패 뒤 디스크를 다시 읽으면 팩 전용 구성의 거절을 지나간다.
        string text;
        if ( pTypeInfo != nullptr && AssetIO::readTextAsset( assetID, text ) == false )
        {
            SW_LOG_ERROR_ID( "Xml.FileNotFound", "XML load failed: %# (%#) - file not found", assetID.view(), pTypeInfo->_name.c_str() );
            return false;
        }
        return parseDesc( assetID.view(), assetID, text, pDesc, pTypeInfo, params );
    }

    bool ReflectedXMLFile::loadDescFromDiskFileInternal( const DiskPath& diskPath, void* pDesc, const TypeInfo* pTypeInfo, const ReflectedXMLReadParams& params )
    {
        // 디스크 파일은 부르는 쪽이 이름(`loadDescFromDiskFile`)으로 고른 것이다 — 에셋 id 읽기가 실패한 뒤 넘어오는 길이 아니다.
        string text;
        if ( pTypeInfo != nullptr && AssetIO::readTextFile( diskPath, text ) == false )
        {
            SW_LOG_ERROR_ID( "Xml.FileNotFound", "XML load failed: %# (%#) - file not found", diskPath.str(), pTypeInfo->_name.c_str() );
            return false;
        }
        return parseDesc( diskPath.str(), AssetID{}, text, pDesc, pTypeInfo, params );
    }

    bool ReflectedXMLFile::parseDesc( string_view sourceName, const AssetID& assetID, const string& text, void* pDesc, const TypeInfo* pTypeInfo, const ReflectedXMLReadParams& params )
    {
        if ( pTypeInfo == nullptr )
        {
            // 리플렉션 생성물이 빠졌다는 뜻이다. 파일 탓이 아니므로 문장을 따로 둔다.
            SW_LOG_ERROR_ID( "Reflection.TypeInfoMissing", "TypeInfo not found (%#) - reflection generation is missing", sourceName );
            return false;
        }

        // PROPERTY 그래프를 그대로 읽는다 — 필드를 손으로 읽으면 필드를 더할 때마다 파서와 라이터를 같이 고쳐야 하고,
        // 하나만 빠뜨리면 조용히 빈 값이 된다. 모르는 이름 · 읽지 못한 값 · `Min`/`Max` 밖 값은 이름과 함께 오류다(설정 JSON 과 같은 계약).
        // 부모를 가리키면 한 벌로 펼친 뒤 읽는다 — 읽기 규칙(모르는 이름 · 범위)은 펼친 결과에 그대로 걸린다.
        string flatText;
        bool   bComposed = false;
        if ( AssetComposer::forType( *pTypeInfo ).withAsset( assetID ).compose( text, sourceName, flatText, bComposed ) == false )
            return false;
        string_view composedText = bComposed ? string_view( flatText ) : string_view( text );
        string      transformedText;
        if ( params._pTransform != nullptr )
        {
            if ( params._pTransform( composedText, sourceName, transformedText ) == false )
                return false; // 까닭은 펼치는 함수가 알렸다
            if ( transformedText.empty() == false )
                composedText = transformedText;
        }
        // 필수 칸은 부모를 펼친 글에서 본다(자식이 물려받은 칸도 적힌 것이다).
        bool bRead = false;
        if ( params._bSnapshot )
        {
            // 범위 밖 값(`Rejected`)은 칸에 이미 들어 있다. 거절하면 되돌리기가 문서를 잃는다 — 저장이 따로 거절한다.
            vector<SchemaOrphanValue> listOrphan;
            const SerializeReadResult result = XMLSerializer::deserialize( pDesc, *pTypeInfo, composedText, SerializeReadParams::soft( listOrphan ) )._result;
            bRead                            = StrictReadResult( *pTypeInfo, result == SerializeReadResult::Rejected ? SerializeReadResult::Read : result, std::move( listOrphan ), {} ).report( sourceName );
        }
        else
        {
            bRead = XMLSerializer::deserialize( pDesc, *pTypeInfo, composedText, SerializeReadParams().reportAs( sourceName ) ).isRead();
        }
        if ( params._pOutBaseID != nullptr )
            *params._pOutBaseID = bRead ? DataInheritance::findBasePath( text ) : string{};
        return bRead;
    }

    bool ReflectedXMLFile::saveCompleteText( const AbsolutePath& absPath, const string& xmlText )
    {
        if ( absPath.str().empty() )
        {
            SW_LOG_ERROR_ID( "AssetSave.EmptyPath", "저장 경로가 비어 있어 에셋을 저장하지 않는다" );
            return false;
        }
        return AssetSaveUtil::saveText( absPath, AssetSaveUtil::SaveText::makeComplete( xmlText ) );
    }

    bool ReflectedXMLFile::saveDescInternal( const AbsolutePath& absPath, const void* pDesc, const void* pParent, const string_view baseID, const TypeInfo* pTypeInfo )
    {
        if ( pTypeInfo == nullptr )
        {
            SW_LOG_ERROR_ID( "Reflection.TypeInfoMissing", "TypeInfo not found (%#) - reflection generation is missing", absPath.str() );
            return false;
        }

        if ( pParent == nullptr )
            return XMLSerializer::saveToFile( absPath, pDesc, *pTypeInfo );
        return AssetSaveUtil::saveDelta( absPath, XMLSerializer::serialize( pDesc, *pTypeInfo ), XMLSerializer::serialize( pParent, *pTypeInfo ), DataInheritanceSchema::makeFromType( *pTypeInfo ), baseID );
    }
} // namespace sw
