#include <windows.h>
#include <winhttp.h>

#include "utils.h"

#define complete_past_writes_before_future_reads() _WriteBarrier(); _ReadBarrier(); _mm_mfence();
typedef HINTERNET RequestHandle;
typedef HINTERNET ConnectionHandle;
typedef HANDLE FileHandle;
thread_local Arena thread_local_arena;

#include "main.cpp"



uint64_t platform_write_entire_file(PlatformFileHandle *handle, char *buffer, uint64_t buffer_size) {

        DWORD bytes_written = 0;
        BOOL ok = WriteFile(handle->file_handle, buffer,
                       buffer_size, &bytes_written, NULL);

        if (!ok) {
                return 0;
        } else {
                return bytes_written;
        }
}

bool platform_create_file(PlatformFileHandle *handle, const char *filepath) {
        handle->file_handle = CreateFileA((LPCSTR)filepath,
                                    GENERIC_WRITE, FILE_SHARE_WRITE, NULL,
                                    CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

        if (handle->file_handle == INVALID_HANDLE_VALUE) return false;

        return true;

}

void platform_close_file_handle(PlatformFileHandle *handle) {
        CloseHandle(handle->file_handle);
}

void platform_create_directory_path(StringU8 path) {
                StringBuilderU8 path = {};
                string_builder_u8_init(&app_state.temp_arena, &path, KILOBYTES(1));

                int first_slssh = string_u8_index_of_char(path, '/'); 


                string_builder_u8_append(&path, app_state.output_dir);
                CreateDirectory((LPCSTR)path.content, NULL);
                string_builder_u8_append(&path,
                                         string_u8_from_cstring("/api"));
                CreateDirectory((LPCSTR)path.content, NULL);
                string_builder_u8_append(&path,
                                         string_u8_from_cstring("/v2"));
                CreateDirectory((LPCSTR)path.content, NULL);
                string_builder_u8_append(
                        &path, string_u8_from_cstring("/epubs"));
                CreateDirectory((LPCSTR)path.content, NULL);
                string_builder_u8_append(
                        &path, string_u8_from_cstring("/urn-orm-book-"));
                string_builder_u8_append(&path, app_state.book_id);
                CreateDirectory((LPCSTR)path.content, NULL);
                string_builder_u8_append(
                        &path, string_u8_from_cstring("/files"));
                CreateDirectory((LPCSTR)path.content, NULL);
                string_builder_u8_append(
                        &path, string_u8_from_cstring("/assets"));
                CreateDirectory((LPCSTR)path.content, NULL);

                path.length -= sizeof("/assets") - 1;
                memset(path.content + path.length, 0, path.capacity - path.length);
                string_builder_u8_append(&path, string_u8_from_cstring("/graphics"));
                CreateDirectory((LPCSTR)path.content, NULL);

                arena_clear(&app_state.temp_arena);

}

DWORD WINAPI work_queue_start_routine(LPVOID parameter) {
        uint64_t thread_arena_capacity = (uint64_t)(parameter);
        arena_init(&thread_local_arena, thread_arena_capacity);

        for (;;) {
                dequeue_work_queue_entry(&work_queue);
        }

        return 0;
}

void work_queue_init(Arena *a, WorkQueue *wq, uint32_t thread_count, uint32_t work_capacity, 
                     uint64_t thread_arena_capacity) {
        work_queue.requests_capacity = work_capacity;
                work_queue.requests = (WorkQueueEntry *)arena_alloc(
                        a, sizeof(WorkQueueEntry) * work_capacity);

        for (int i = 0; i < thread_count; ++i) {
                CreateThread(NULL, 0, work_queue_start_routine, 
                             (void *)(thread_arena_capacity), 0, NULL);
        }


}

void dequeue_work_queue_entry(WorkQueue *wq) {
        uint64_t head = wq->head;
        uint64_t next_head_index = head + 1;
        if (head < wq->tail) {
                uint64_t head_index = InterlockedCompareExchange(
                        &wq->head, next_head_index, head);

                complete_past_writes_before_future_reads();

                if (head_index == head) {
                        uint64_t queue_mask = wq->requests_capacity - 1;
                        WorkQueueEntry *entry =
                                &work_queue
                                         .requests[head_index & queue_mask];

                        entry->callback(entry->callback_args);

                        complete_past_writes_before_future_reads();

                        InterlockedIncrement(&wq->completion_count);
                }
        } else {
                uint64_t tail = wq->tail;
                WaitOnAddress(&wq->tail, &tail, sizeof(&wq->tail), INFINITE);
        }
}

void inline begin_producer(WorkQueue *wq) {
        InterlockedIncrement(&wq->producer_count);
}

void inline end_producer(WorkQueue *wq) {
       InterlockedDecrement(&wq->producer_count);
       WakeByAddressSingle((PVOID)&wq->producer_count);
}

void enqueue_work_queue_entry(WorkQueue *wq, WorkQueueEntry entry)
{
        // TODO(Ray): Make make multiproducer safe safe
        // need bounds check on size of queue and just block if you can't add anymore data

        assert(wq->tail >= wq->head); // assume the queue is never full

        for (;;) {
                uint64_t tail = wq->tail;
                uint64_t head = wq->head;
                uint64_t next_tail_index = tail + 1;
                uint64_t mask = wq->requests_capacity - 1;

                // need to use relative offsets because tail may wrap before head
                if ((tail - head) < wq->requests_capacity) {
                        uint64_t actual_tail = InterlockedCompareExchange(
                                &wq->tail, next_tail_index, tail);

                        if (tail == actual_tail) {

                                wq->requests[actual_tail & mask] = entry;
                                complete_past_writes_before_future_reads();
                                WakeByAddressAll((PVOID)&wq->tail);
                                break;
                        }
                } else {
                        YieldProcessor();
                }
        }
}

struct ResponseDataAndNoitfyFunc {
        ResponseNotifyFunc *func;
        RequestData *data;
        void *args;
};

void send_http_get_and_register_response_callback(
        PlatformConnection *connection,
        ResponseNotifyFunc *callback_on_response, RequestData *data, void *args)
{
        wchar_t wide_char_request[1024];

        int chars_written = MultiByteToWideChar(CP_UTF8, 0, data->resource_url,
                                                data->resource_url_length, wide_char_request,
                                                1024);
        // headers can be large
        int headers_chars_needed = MultiByteToWideChar(CP_UTF8, 0, (LPCCH)data->headers,
                                               data->headers_length, NULL, 0);
        assert(chars_written < 1024);
        wide_char_request[1023] = 0;

        wchar_t *headers = (wchar_t *)VirtualAlloc(
                0, headers_chars_needed * sizeof(wchar_t) + 1 +
                        sizeof(ResponseDataAndNoitfyFunc),
                MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);

        chars_written = MultiByteToWideChar(CP_UTF8, 0, (LPCCH)data->headers,
                            data->headers_length, headers, headers_chars_needed);
        headers[chars_written] = 0;

        //not too sure if null terminator counts

        HINTERNET request = WinHttpOpenRequest(connection->connection_handle, L"GET",
                                               wide_char_request,
                                               NULL, WINHTTP_NO_REFERER,
                                               WINHTTP_DEFAULT_ACCEPT_TYPES,
                                               WINHTTP_FLAG_SECURE);

        ResponseDataAndNoitfyFunc *data_and_callback =
                (ResponseDataAndNoitfyFunc *)(headers + headers_chars_needed + 1);

        data_and_callback->func = callback_on_response;
        data_and_callback->data = data;

        BOOL ok = WinHttpSetOption(request, WINHTTP_OPTION_CONTEXT_VALUE,
                                   &data_and_callback, sizeof(data_and_callback));

        ok = WinHttpSendRequest(request, headers, -1, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);

}


void CALLBACK http_request_callback(HINTERNET request, DWORD_PTR context,
                                    DWORD status, LPVOID info,
                                    DWORD info_length)
{
        switch (status) {
        case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE: {
                BOOL ok = WinHttpReceiveResponse(request, NULL);

                if (!ok) {
                        fprintf(stderr, "Error receiving response\n");
                }

        } break;

        case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE: {
                ResponseDataAndNoitfyFunc *data_and_func = (ResponseDataAndNoitfyFunc *)(context);
                data_and_func->func(data_and_func->data, data_and_func->args);
                VirtualFree(data_and_func, 0, MEM_RELEASE);

        } break;

        case WINHTTP_CALLBACK_STATUS_READ_COMPLETE: {
                Arena *thread_arena = (Arena *)context;
                if (info_length == 0) {
                        ((uint32_t *)thread_arena->memory)[0] = 1;
                } else {
                        arena_alloc(thread_arena,
                                    info_length); //inc the size

                        WinHttpReadData(request,
                                        (char *)thread_arena->memory +
                                                thread_arena->size,
                                        MEGABYTES(100), NULL);
                }

        } break;
        }
}

uint32_t read_request_into_buffer(PlatformRequest request, void *buffer) {
        DWORD total_bytes_read = 0;
        DWORD bytes_read = 0;
        do {
                BOOL ok = WinHttpReadData(request.request_handle, buffer,
                                          MEGABYTES(100), &bytes_read);

                if (ok) {
                        total_bytes_read += bytes_read;
                } else {
                        return 0;
                }

        } while (bytes_read != 0);

        return total_bytes_read;
}


int main(int argc, char *argv[])
{
        AppState app_state = {};
        arena_init(&app_state.main_arena, MEGABYTES(5));
        arena_init(&app_state.temp_arena, KILOBYTES(256));

        // parse arguments
        app_state.output_dir = string_u8_from_cstring("out");
        for (int i = 1; i < argc; ++i) {
                if (!strncmp(argv[i], "-c", 2)) {
                        if (i + 1 < argc) {
                                StringU8 cookie_arg_str = {};
                                cookie_arg_str.content = (uint8_t *)argv[++i];
                                cookie_arg_str.length = strlen(argv[i]);

                                StringU8 cookie_header_key = string_u8_from_cstring("cookie: ");
                                StringU8 full_cookie_header = string_u8_concat(
                                        &app_state.main_arena, cookie_header_key,
                                        cookie_arg_str);

                                app_state.user_cookie = full_cookie_header;
                        } else {
                                fprintf(stderr, "-c must be followed by a cookie string");
                                return 1;
                        }
                }

                if (!strncmp(argv[i], "-o", 2)) {
                        if (i + 1 < argc) {
                                app_state.output_dir.content = (uint8_t *)argv[++i];
                                app_state.output_dir.length = strlen(argv[i]);
                        } else {
                                fprintf(stderr, "-o must be follwed by a directory");
                                return 1;
                        }
                }

                if (!strncmp(argv[i], "-b", 2)) {
                        if (i + 1 < argc) {
                                app_state.book_id.content = (uint8_t *)argv[++i];
                                app_state.book_id.length = strlen(argv[i]);
                        } else {
                                fprintf(stderr, "please provide a book id");
                                return 1;
                        }
                }
        }

        if (!app_state.user_cookie.length) {
                fprintf(stderr, "You must pass in a cookie argument with -c");
                return 1;
        }

        if (!app_state.book_id.length) {
                fprintf(stderr, "You must pass in a book id argument with -b");
                return 1;
        }

        // Create required output directories
        {
                StringBuilderU8 path = {};
                string_builder_u8_init(&app_state.temp_arena, &path, KILOBYTES(1));

                string_builder_u8_append(&path, app_state.output_dir);
                CreateDirectory((LPCSTR)path.content, NULL);
                string_builder_u8_append(&path,
                                         string_u8_from_cstring("/api"));
                CreateDirectory((LPCSTR)path.content, NULL);
                string_builder_u8_append(&path,
                                         string_u8_from_cstring("/v2"));
                CreateDirectory((LPCSTR)path.content, NULL);
                string_builder_u8_append(
                        &path, string_u8_from_cstring("/epubs"));
                CreateDirectory((LPCSTR)path.content, NULL);
                string_builder_u8_append(
                        &path, string_u8_from_cstring("/urn-orm-book-"));
                string_builder_u8_append(&path, app_state.book_id);
                CreateDirectory((LPCSTR)path.content, NULL);
                string_builder_u8_append(
                        &path, string_u8_from_cstring("/files"));
                CreateDirectory((LPCSTR)path.content, NULL);
                string_builder_u8_append(
                        &path, string_u8_from_cstring("/assets"));
                CreateDirectory((LPCSTR)path.content, NULL);

                path.length -= sizeof("/assets") - 1;
                memset(path.content + path.length, 0, path.capacity - path.length);
                string_builder_u8_append(&path, string_u8_from_cstring("/graphics"));
                CreateDirectory((LPCSTR)path.content, NULL);

                arena_clear(&app_state.temp_arena);
        }

        WorkQueue work_queue = {};
        work_queue_init(&app_state.main_arena, &work_queue, 4, 1024, GIGABYTES(1));

        HINTERNET session = WinHttpOpen(L"I be downloading",
                                        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                        WINHTTP_NO_PROXY_NAME,
                                        WINHTTP_NO_PROXY_BYPASS, 0);

        HINTERNET connection = WinHttpConnect(session, L"learning.oreilly.com",
                                              INTERNET_DEFAULT_HTTPS_PORT, 0);

        StringBuilderU8 main_request_url = {};
        StringU8 main_request_url_prefix = string_u8_from_cstring("api/v2/epubs/urn:orm:book:");
        StringU8 main_request_url_suffix = string_u8_from_cstring("/files/?limit=400000000");
        string_builder_u8_init(&app_state.temp_arena, &main_request_url,
                               main_request_url_prefix.length + main_request_url_suffix.length + 256);

        string_builder_u8_append(&main_request_url, main_request_url_prefix);
        string_builder_u8_append(&main_request_url, app_state.book_id);
        string_builder_u8_append(&main_request_url, main_request_url_suffix);

        HINTERNET request = WinHttpOpenRequest(
                connection, L"GET",
                (LPCWSTR)string_u16_from_string_u8(&app_state.temp_arena,
                                                   string_builder_u8_to_string(&main_request_url)).content,
                NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                WINHTTP_FLAG_SECURE);

        BOOL ok = WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, -1,
                                     WINHTTP_NO_REQUEST_DATA, 0, 0, 0);

        if (!ok) {
                fprintf(stderr, "Error sending Request");
        }

        ok = WinHttpReceiveResponse(request, NULL);

        if (!ok) {
                fprintf(stderr, "Error receiving response");
        }

        DWORD size = 0;
        DWORD bytes_read = 0;
        uint8_t *response_start = (uint8_t *)(app_state.main_arena.memory) +
                                  app_state.main_arena.size;
        do {
                if (!WinHttpQueryDataAvailable(request, &size)) {
                        break;
                }

                if (!WinHttpReadData(request,
                                     (uint8_t *)(app_state.main_arena.memory) +
                                             app_state.main_arena.size,
                                     size, &bytes_read)) {
                        break;
                }

                arena_alloc(&app_state.main_arena, bytes_read);

        } while (size > 0);

        StringU8 response_string = {};
        response_string.content = response_start;
        response_string.length = app_state.main_arena.size;

        WinHttpCloseHandle(request);
        WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);

        //create a new async session

        session = WinHttpOpen(L"I be downloading ASYNC",
                              WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS,
                              WINHTTP_FLAG_ASYNC);

        WinHttpSetStatusCallback(
                session, http_request_callback,
                WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_ALL_NOTIFICATIONS,
                0);

        app_state.connection.connection_handle =
                WinHttpConnect(session, L"learning.oreilly.com",
                               INTERNET_DEFAULT_HTTPS_PORT, 0);

        StringBuilderU8 manifest_builder = {};
        manifest_builder.capacity = KILOBYTES(200);
        manifest_builder.content = (uint8_t *)arena_alloc(
                &app_state.main_arena, manifest_builder.capacity);

        StringBuilderU8 spine_builder = {};
        spine_builder.capacity = KILOBYTES(5);
        spine_builder.content = (uint8_t *)arena_alloc(&app_state.main_arena, spine_builder.capacity);

        // get CSS
        {
                static const char styles_url_prefix[] =
                        "https://learning-oreilly-com.liverpool.idm.oclc.org/api/v2/epubs/urn:orm:book:";
                static const char styles_url_suffix[] = "/files/epub.css";
                StringBuilderU8 styles_url = {};
                string_builder_u8_init(&app_state.main_arena, &styles_url,
                                       sizeof(styles_url_prefix) + app_state.book_id.length + sizeof(styles_url_suffix));

                string_builder_u8_append(&styles_url, string_u8_from_cstring(styles_url_prefix));
                string_builder_u8_append(&styles_url, app_state.book_id);
                string_builder_u8_append(&styles_url, string_u8_from_cstring(styles_url_suffix));

                process_url_and_send_request(&app_state,
                        &manifest_builder, &spine_builder,
                        string_builder_u8_to_string(&styles_url));
        }

        //Process entire book
        {
                StringU8 quote_match = string_u8_from_cstring("\"");

                StringU8 content_url = string_u8_view_after_match_end(
                        response_string,
                        string_u8_from_cstring("url\":\""));

                while (content_url.length) {
                        content_url.length = string_u8_index_from_match_end(
                                content_url, quote_match);

                        StringU8 string_from_content = string_slice_length(
                                response_string,
                                content_url.content -
                                        response_string.content);

                        process_url_and_send_request(&app_state,
                                                     &manifest_builder,
                                                     &spine_builder,
                                                     content_url);

                        content_url = string_u8_view_after_match_end(
                                string_from_content,
                                string_u8_from_cstring("url\":\""));
                }
                // Wait for all producers and all work to be completed
                while (work_queue.completion_count !=
                               work_queue.tail ||
                       work_queue.producer_count != 0 ||
                       work_queue.requests_in_flight != 0) {
                        YieldProcessor();
                }
        }

        // Build & write content.opf
        {
                static const char opf_header[] =
                        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n <package version=\"2.0\"\n xmlns=\"http://www.idpf.org/2007/opf\"\n unique-identifier=\"BookId\">\n <metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n <dc:title>My Book</dc:title>\n <dc:language>en</dc:language>\n <dc:identifier id=\"BookId\">urn:uuid:12345</dc:identifier>\n </metadata>\n";
                StringBuilderU8 opf_builder = {};
                string_builder_u8_init(&app_state.main_arena, &opf_builder,
                                       manifest_builder.length +
                                               spine_builder.length +
                                               sizeof(opf_header) + 512);

                string_builder_u8_append(
                        &opf_builder,
                        string_u8_from_cstring(opf_header));
                string_builder_u8_append(
                        &opf_builder,
                        string_u8_from_cstring("<manifest>\n"));
                string_builder_u8_append(
                        &opf_builder,
                        string_builder_u8_to_string(&manifest_builder));
                string_builder_u8_append(
                        &opf_builder,
                        string_u8_from_cstring("</manifest>\n"));
                string_builder_u8_append(
                        &opf_builder,
                        string_u8_from_cstring("<spine toc=\"ncx\">\n"));
                string_builder_u8_append(
                        &opf_builder,
                        string_builder_u8_to_string(&spine_builder));
                string_builder_u8_append(
                        &opf_builder,
                        string_u8_from_cstring("</spine>\n"));
                string_builder_u8_append(
                        &opf_builder,
                        string_u8_from_cstring("</package>"));

                StringU8 content_opf_path = get_download_path_from_filename(
                        &app_state.temp_arena,
                        string_u8_from_cstring("content.opf"),
                        app_state.output_dir);
                HANDLE content_opf_file_handle =
                        CreateFileA((LPCSTR)content_opf_path.content,
                                    GENERIC_WRITE, FILE_SHARE_WRITE, NULL,
                                    CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

                DWORD bytes_written = 0;
                ok = WriteFile(content_opf_file_handle, opf_builder.content,
                               opf_builder.length, &bytes_written, NULL);
                assert(bytes_written == opf_builder.length);

                arena_clear(&app_state.temp_arena);
        }

        // write metainf container.xml
        {
                StringBuilderU8 meta_inf_container_path = {};
                string_builder_u8_init(&app_state.temp_arena,
                                       &meta_inf_container_path,
                                       sizeof("META-INF/container.xml") +
                                       app_state.output_dir.length + 1);
                string_builder_u8_append(&meta_inf_container_path, app_state.output_dir);
                string_builder_u8_append(
                        &meta_inf_container_path,
                        string_u8_from_cstring("/META-INF"));
                CreateDirectoryA((LPCSTR)meta_inf_container_path.content, NULL);
                string_builder_u8_append(
                        &meta_inf_container_path,
                        string_u8_from_cstring("/container.xml"));

                HANDLE meta_inf_file_handle =
                        CreateFileA((LPCSTR)meta_inf_container_path.content,
                                    GENERIC_WRITE, FILE_SHARE_WRITE, NULL,
                                    CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
                DWORD bytes_written = 0;
                const char container_xml_content[] =
                        "<?xml version=\"1.0\"?><container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"> <rootfiles> <rootfile full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/> </rootfiles> </container> ";
                WriteFile(meta_inf_file_handle, container_xml_content,
                          sizeof(container_xml_content) - 1, &bytes_written,
                          NULL);
                assert(bytes_written == sizeof(container_xml_content) - 1);

                arena_clear(&app_state.temp_arena);
        }

        // write mimetype
        {

                StringU8 mimetype_filepath = get_download_path_from_filename(
                        &app_state.temp_arena,
                        string_u8_from_cstring("mimetype"), app_state.output_dir);
                HANDLE mime_type_file_handle =
                        CreateFileA((LPCSTR)mimetype_filepath.content,
                                    GENERIC_WRITE, FILE_SHARE_WRITE, NULL,
                                    CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

                const char mimetype_content[] = "application/epub+zip";
                DWORD bytes_written = 0;
                WriteFile(mime_type_file_handle, mimetype_content,
                          sizeof(mimetype_content) - 1, &bytes_written, NULL);

                assert(bytes_written == sizeof(mimetype_content) - 1);
        }

        arena_destroy(&app_state.temp_arena);
        arena_destroy(&app_state.main_arena);

        return 0;
}
