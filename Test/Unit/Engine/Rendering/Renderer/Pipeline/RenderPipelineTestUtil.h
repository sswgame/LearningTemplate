/**
 * @file RenderPipelineTestUtil.h
 * @brief 테스트가 파이프라인 XML 을 글로 지어 읽는 도우미입니다. 기본 판은 패스 하나(SceneColor · SceneDepth)를 든 최소 파이프라인이다.
 * @details 파이프라인 테스트와, 가짜 장치로 `FrameRenderer` 를 세우는 렌더러 테스트가 같은 판을 쓴다. 배포 구성은 `Test/` 를 짓지 않는다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"

#include "Framework/TestCaseRegistration.h"

namespace sw::test
{
    struct RenderPipelineTestUtil
    {
        static constexpr const utf8* kOpaqueState = "_bEnableDepthTest=\"true\" _bEnableDepthWrite=\"true\" _cullMode=\"Back\"";

        /** @brief 메시 패스 하나를 든 파이프라인 XML 입니다. @p pipelineExtra 는 루트 안에 그대로 넣습니다. */
        static string makeXML( string_view passAttributes, string_view rootAttributes = "", string_view pipelineExtra = "",
                               string_view attachments  = "<RenderPassAttachment _name=\"SceneDepth\" _role=\"SceneDepth\" _format=\"D24_UNORM_S8_UINT\" _clearDepth=\"1\" _loadOp=\"Clear\"/>",
                               string_view permutations = "" )
        {
            string xml = "<RenderPipelineDesc _name=\"Test\" ";
            xml.append( rootAttributes );
            xml += "><_listAttachment><RenderPassAttachment _name=\"SceneColor\" _role=\"SourceColor\" _format=\"R16G16B16A16_FLOAT\" _clearColor=\"0,0,0,1\" _loadOp=\"Clear\"/>";
            xml.append( attachments );
            xml += "</_listAttachment><_listPass><RenderGraphPassDesc _name=\"Pass\" ";
            xml.append( passAttributes );
            xml += "><_listInput/><_listOutput><item>SceneColor</item></_listOutput><_listPermutation>";
            xml.append( permutations );
            xml += "</_listPermutation></RenderGraphPassDesc></_listPass>";
            xml.append( pipelineExtra );
            xml += "</RenderPipelineDesc>";
            return xml;
        }

        /**
         * @brief @p inoutXML 의 첫 @p marker 앞에 @p text 를 넣습니다. 표시가 없으면(기준 XML 이 바뀌었다) 테스트 실패로 남기고 false 다 — 찾지 못한 자리(npos)에 넣어 멈추지 않는다.
         */
        [[nodiscard]] static bool insertBefore( string& inoutXML, string_view marker, string_view text )
        {
            const size_t position = inoutXML.find( marker );
            SW_EXPECT_TRUE( position != string::npos );
            if ( position == string::npos )
                return false;
            inoutXML.insert( position, text.data(), text.size() );
            return true;
        }

        [[nodiscard]] static bool load( RenderPipelineAsset& asset, const string& xml )
        {
            const AbsolutePath path = test::TestRunner::makeScratchPath( "pipeline.xml" );
            SW_EXPECT_TRUE( FileUtil::writeFile( path, xml ).has_value() );
            return asset.loadFromFile( path );
        }

        /**
         * @brief 콘텐츠의 파이프라인 폴더(`engine/pipelines`, @p bGamePacks 면 `game` · `dev` 의 `pipelines` 도)에 있는 XML 의 에셋 id 입니다.
         * @details 폴더를 훑으므로 새로 더한 파이프라인이 목록을 고치지 않아도 테스트에 든다.
         */
        [[nodiscard]] static vector<string> collectPipelineIDs( bool bGamePacks )
        {
            const AssetPaths&   paths       = engine::EngineScopeUtil::getSubsystem<AssetPaths>();
            const AbsolutePath& contentRoot = paths.getRootFolderPath();
            vector<string>      listDomain{ "engine" };
            if ( bGamePacks )
            {
                const vector<string> listProject = AssetPaths::collectProjectDomains( contentRoot );
                listDomain.insert( listDomain.end(), listProject.begin(), listProject.end() );
            }
            vector<string> listID;
            for ( const string& domain : listDomain )
            {
                const AbsolutePath folder = AssetPaths::joinContentPath( contentRoot, domain ).join( "pipelines" );
                if ( FileUtil::isFolder( folder ) == false )
                    continue; // 파이프라인을 두지 않은 도메인
                vector<AbsolutePath> listFile;
                SW_EXPECT_TRUE( FileUtil::collectFiles( folder, ".xml", listFile, ScanDepth::Recursive ) );
                for ( const AbsolutePath& file : listFile )
                {
                    listID.push_back( paths.toAssetID( file ) );
                }
            }
            SW_EXPECT_TRUE( listID.empty() == false );
            return listID;
        }

        /** @brief 메시 패스의 렌더 상태 표기 @p state 로 읽습니다. */
        [[nodiscard]] static bool loadMeshState( RenderPipelineAsset& asset, string_view state, string_view type = "ForwardOpaque", bool bDepthAttachment = true )
        {
            string attributes = "_type=\"";
            attributes.append( type );
            attributes += "\" ";
            if ( bDepthAttachment )
                attributes += "_depthAttachment=\"SceneDepth\" ";
            attributes.append( state );
            return load( asset, makeXML( attributes ) );
        }
    };
} // namespace sw::test
