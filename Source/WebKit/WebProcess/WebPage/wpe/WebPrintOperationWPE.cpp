/*
 * Copyright (C) 2012 Igalia S.L.
 * Copyright (C) 2026 Jangada
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY APPLE INC. AND ITS CONTRIBUTORS ``AS IS''
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO,
 * THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL APPLE INC. OR ITS CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF
 * THE POSSIBILITY OF SUCH DAMAGE.
 */

#include "config.h"
#include "WebPrintOperationWPE.h"

#if PLATFORM(WPE)

#include "APIError.h"
#include <WebCore/Document.h>
#include <WebCore/DocumentLoader.h>
#include <WebCore/FrameDestructionObserverInlines.h>
#include <WebCore/FrameLoader.h>
#include <WebCore/GraphicsContextSkia.h>
#include <WebCore/LocalFrameInlines.h>
#include <WebCore/PrintContext.h>
#include <WebCore/ResourceError.h>
#include <wtf/TZoneMallocInlines.h>
#include <wtf/URL.h>
#include <wtf/glib/GRefPtr.h>

WTF_IGNORE_WARNINGS_IN_THIRD_PARTY_CODE_BEGIN
#include <skia/core/SkCanvas.h>
#include <skia/core/SkPictureRecorder.h>
#include <skia/core/SkStream.h>
#include <skia/docs/SkPDFDocument.h>
#if USE(SKIA_ENCODERS)
#include <skia/docs/SkPDFJpegHelpers.h>
#endif
WTF_IGNORE_WARNINGS_IN_THIRD_PARTY_CODE_END

namespace WebKit {

WTF_MAKE_TZONE_ALLOCATED_IMPL(WebPrintOperationWPE);

WebPrintOperationWPE::WebPrintOperationWPE(const PrintInfo& printInfo)
    : m_printInfo(printInfo)
{
}

WebPrintOperationWPE::~WebPrintOperationWPE()
{
    if (m_idleSourceID)
        g_source_remove(m_idleSourceID);

    // Destroyed before finishing: whoever is waiting still gets an answer.
    if (auto completionHandler = WTF::move(m_completionHandler))
        completionHandler(nullptr, WebCore::ResourceError(API::Error::webKitPrintErrorDomain(), API::Error::Print::Generic, frameURL(), "Printing was cancelled"_s));
}

void WebPrintOperationWPE::startPrint(WebCore::PrintContext* printContext, PrintCompletionHandler&& completionHandler)
{
    ASSERT(!m_completionHandler);
    ASSERT(!m_idleSourceID);

    m_printContext = printContext;
    m_completionHandler = WTF::move(completionHandler);
    m_pages.clear();
    m_nextPage = 0;

    if (!m_printContext || m_printInfo.paperSize.isEmpty()) {
        fail("Invalid paper size"_s);
        return;
    }

    // The page's @page margins win over the requested ones: the pages were laid
    // out with them (beginPrinting uses PrintContext::computedPageSize()), so they
    // are drawn with them too.
    m_printInfo.margin = m_printContext->computedPageMargin(m_printInfo.margin);

    m_pages.reserveCapacity(std::max<size_t>(m_printContext->pageCount(), 1));

    if (m_printInfo.printMode == PrintInfo::PrintMode::Sync) {
        // window.print(): the web process is blocked waiting for the reply to a
        // synchronous message, so its main loop does not run. Draw all pages now,
        // without a nested main loop.
        while (renderNextPage()) { }
        finish();
        return;
    }

    // One page per idle, so the page keeps handling its own events between pages.
    m_idleSourceID = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE + 10, renderPagesIdle, this, nullptr);
}

gboolean WebPrintOperationWPE::renderPagesIdle(gpointer userData)
{
    auto& printOperation = *static_cast<WebPrintOperationWPE*>(userData);
    if (printOperation.renderNextPage())
        return G_SOURCE_CONTINUE;

    printOperation.m_idleSourceID = 0;
    // The completion handler may destroy the operation: nothing can touch it after this.
    printOperation.finish();
    return G_SOURCE_REMOVE;
}

bool WebPrintOperationWPE::renderNextPage()
{
    if (!m_printContext || !m_printContext->frame())
        return false;

    size_t pageCount = m_printContext->pageCount();
    if (m_nextPage < pageCount)
        renderPage(m_nextPage++);
    return m_nextPage < pageCount;
}

void WebPrintOperationWPE::renderPage(size_t pageIndex)
{
    const auto& paperSize = m_printInfo.paperSize;
    const auto& margin = m_printInfo.margin;
    float scale = m_printInfo.pageSetupScaleFactor > 0 ? m_printInfo.pageSetupScaleFactor : 1;

    SkPictureRecorder recorder;
    SkCanvas* canvas = recorder.beginRecording(paperSize.width(), paperSize.height());
    canvas->save();
    // As in the GTK port: the scale applies to the margins too.
    if (scale != 1)
        canvas->scale(scale, scale);
    canvas->translate(margin.left(), margin.top());
    {
        WebCore::GraphicsContextSkia graphicsContext(*canvas, WebCore::RenderingMode::Unaccelerated, WebCore::RenderingPurpose::Unspecified);
        float pageWidth = paperSize.width() - margin.left() - margin.right();
        m_printContext->spoolPage(graphicsContext, static_cast<int>(pageIndex), pageWidth / scale);
    }
    canvas->restore();
    m_pages.append(recorder.finishRecordingAsPicture());
}

static SkPDF::DateTime skiaDateTimeNow()
{
    GRefPtr<GDateTime> now = adoptGRef(g_date_time_new_now_local());
    return SkPDF::DateTime {
        .fTimeZoneMinutes = static_cast<int16_t>((g_date_time_get_utc_offset(now.get()) / G_USEC_PER_SEC) / 60),
        .fYear = static_cast<uint16_t>(g_date_time_get_year(now.get())),
        .fMonth = static_cast<uint8_t>(g_date_time_get_month(now.get())),
        .fDayOfWeek = static_cast<uint8_t>(g_date_time_get_day_of_week(now.get()) % 7),
        .fDay = static_cast<uint8_t>(g_date_time_get_day_of_month(now.get())),
        .fHour = static_cast<uint8_t>(g_date_time_get_hour(now.get())),
        .fMinute = static_cast<uint8_t>(g_date_time_get_minute(now.get())),
        .fSecond = static_cast<uint8_t>(g_date_time_get_second(now.get()))
    };
}

void WebPrintOperationWPE::finish()
{
    if (!m_printContext || !m_printContext->frame()) {
        fail("The page went away while printing"_s);
        return;
    }

    // A document with nothing to print still gives one blank sheet.
    if (m_pages.isEmpty()) {
        SkPictureRecorder recorder;
        recorder.beginRecording(m_printInfo.paperSize.width(), m_printInfo.paperSize.height());
        m_pages.append(recorder.finishRecordingAsPicture());
    }

    SkDynamicMemoryWStream stream;
    SkPDF::Metadata metadata;
    metadata.fCreation = skiaDateTimeNow();
    metadata.fModified = metadata.fCreation;
#if USE(SKIA_ENCODERS)
    metadata.jpegDecoder = SkPDF::JPEG::Decode;
    metadata.jpegEncoder = SkPDF::JPEG::Encode;
    // Opaque images (photos) go in as JPEG instead of lossless Flate, which made
    // them most of the file. Images with transparency stay Flate with a soft mask.
    metadata.fEncodingQuality = 85;
#endif
    if (RefPtr document = m_printContext->frame()->document()) {
        auto title = document->title().utf8();
        metadata.fTitle = SkString(title.data(), title.length());
    }

    auto pdf = SkPDF::MakeDocument(&stream, metadata);
    if (!pdf) {
        fail("Could not create the PDF document"_s);
        return;
    }

    // Each page picture is released as soon as it is in the PDF.
    for (auto& page : std::exchange(m_pages, { })) {
        const auto& rect = page->cullRect();
        auto* canvas = pdf->beginPage(rect.width(), rect.height());
        canvas->drawPicture(page);
        pdf->endPage();
        page = nullptr;
    }
    pdf->close();

    complete(WebCore::SharedBuffer::create(Ref<const WebCore::DataSegment> { WebCore::DataSegment::create(stream.detachAsData()) }), { });
}

void WebPrintOperationWPE::fail(const String& description)
{
    complete(nullptr, WebCore::ResourceError(API::Error::webKitPrintErrorDomain(), API::Error::Print::Generic, frameURL(), description));
}

void WebPrintOperationWPE::complete(RefPtr<WebCore::FragmentedSharedBuffer>&& data, WebCore::ResourceError&& error)
{
    if (m_idleSourceID) {
        g_source_remove(m_idleSourceID);
        m_idleSourceID = 0;
    }
    m_pages.clear();
    m_printContext = nullptr;

    // Last thing: the handler may destroy this operation.
    if (auto completionHandler = WTF::move(m_completionHandler))
        completionHandler(WTF::move(data), WTF::move(error));
}

URL WebPrintOperationWPE::frameURL() const
{
    if (!m_printContext || !m_printContext->frame())
        return URL();

    RefPtr documentLoader = m_printContext->frame()->loader().documentLoader();
    return documentLoader ? documentLoader->url() : URL();
}

} // namespace WebKit

#endif // PLATFORM(WPE)
