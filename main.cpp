#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#include <stdio.h>
#include <intrin.h>

#include "tidy.h"
#include "tidybuffio.h"
#include "utils.cpp"
#include "main.h"

#pragma comment(lib, "onecore.lib")
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "tidy_static.lib")

static WorkQueue work_queue;
static wchar_t *USER_COOKIE;


#define REQUEST_TYPE(e, c, s) static RequestType REQUEST_TYPE_##e;
ALL_REQUEST_TYPES
#undef REQUEST_TYPE

static RequestType *RequestTypes[] = {
#define REQUEST_TYPE(e, c, s) &REQUEST_TYPE_##e,
        ALL_REQUEST_TYPES
#undef REQUEST_TYPE
};

static const char *REQUEST_TYPE_STRINGS[] = {
#define REQUEST_TYPE(e, c, s) s,
        ALL_REQUEST_TYPES
#undef REQUEST_TYPE
};

// Adding to the queue should never block, it needs to be large enough
#define WORK_QUEUE_CAPACITY (512)
//TODO(Ray) make the distinction between safe nullterminted String types and those that are just string slices
// String slices should be a distinct type and don't necessarily have null terminators, Strings do have valid null terminators.
//
// TODO(Ray) Race condition, the callback threads can be held up by a small queue size
// Find a way, without just simply making the queu bigger to let callback threads enqueue work. Ideally http reads don't need a callback and can happen syncronously
// Can use MPSC queue to enqueue requests so that callback threads don't block. It's the same problem though, if that queue ends up backed up then what is the callback thread supposed to do?

#define complete_past_writes_before_future_reads() _WriteBarrier(); _ReadBarrier(); _mm_mfence();


StringU8 inline get_resource_from_full_http_address(StringU8 url)
{
        StringU8 slash_match = string_u8_from_cstring("/");

        return string_u8_view_after_match_end(
                string_u8_view_after_match_end(
                        string_u8_view_after_match_end(url, slash_match),
                        slash_match),
                slash_match);
}

StringU8 get_download_path_from_filename(Arena *a, StringU8 filename, StringU8 output_dir) {
        StringU8 result = {};
        if (output_dir.content[output_dir.length - 1] != '/') {
                StringBuilderU8 add_final_slash = {};
                string_builder_u8_init(a, &add_final_slash, filename.length + output_dir.length + 2);
                string_builder_u8_append(&add_final_slash, output_dir);
                string_builder_u8_append(&add_final_slash, string_u8_from_cstring("/"));
                string_builder_u8_append(&add_final_slash, filename);

                return string_builder_u8_to_string(&add_final_slash);
        } else {
                return string_u8_concat(a, output_dir, filename);
        }
}

StringU8 create_download_filepath_from_url_end(Arena *a, StringU8 url, StringU8 output_dir)
{
        StringU8 filename = {};
        for (auto i = url.length; i >= 0; --i) {
                if (url.content[i] == '/') {
                        filename.content = url.content + i + 1;
                        filename.length = url.length - i - 1;
                        break;
                }
        }

        return get_download_path_from_filename(a, filename, output_dir);
}

void create_manifest_item_from_filepath_and_append_to_builder(
        Arena *a, StringBuilderU8 *manifest_builder, StringU8 filepath,
        RequestType rt)
{
        StringBuilderU8 manifest_item_builder = {};
        manifest_item_builder.capacity = KILOBYTES(1);
        manifest_item_builder.content = (uint8_t *)arena_alloc(a, manifest_item_builder.capacity);

        StringU8 item_to_id = string_u8_from_cstring("<item id=\"");
        StringU8 id_to_href = string_u8_from_cstring("\" href=\"./");
        StringU8 href_to_media_type = string_u8_from_cstring("\" media-type=\"");
        StringU8 suffix = string_u8_from_cstring("\"/>\n");

        StringSliceU8 id = string_u8_slice_to(filepath, string_u8_from_cstring("."));

        StringSliceU8 path_without_output_directory = string_u8_slice_after(filepath, string_u8_from_cstring("/"));

        string_builder_u8_append(&manifest_item_builder, item_to_id);
        string_builder_u8_append(&manifest_item_builder, id);
        string_builder_u8_append(&manifest_item_builder, id_to_href);
        string_builder_u8_append(&manifest_item_builder, path_without_output_directory);
        string_builder_u8_append(&manifest_item_builder, href_to_media_type);

        switch (rt) {
                case RequestType::HTML: {
                        string_builder_u8_append(
                                &manifest_item_builder,
                                string_u8_from_cstring("application/xhtml+xml"));
                } break;
                case RequestType::CSS: {
                        string_builder_u8_append(
                                &manifest_item_builder,
                                string_u8_from_cstring("text/css"));
                } break;

                case RequestType::IMAGE: {
                        string_builder_u8_append(
                                &manifest_item_builder,
                                string_u8_from_cstring("image/png"));
                } break;

                case RequestType::OTF: {
                        string_builder_u8_append(
                                &manifest_item_builder,
                                string_u8_from_cstring("application/vnd.ms-opentype"));
                } break;

                default: {
                } break;

        }

        string_builder_u8_append(&manifest_item_builder, suffix);

        string_builder_u8_append(manifest_builder, string_builder_u8_to_string(&manifest_item_builder));
}

void create_spine_string_from_filepath_and_append_to_builder(Arena *a, StringBuilderU8 *spine_builder, StringU8 filepath) {
        StringBuilderU8 spine_item_builder = {};
        spine_item_builder.capacity = 256;
        spine_item_builder.content = (uint8_t *)arena_alloc(a, spine_item_builder.capacity);

        StringSliceU8 id = string_u8_slice_to(filepath, string_u8_from_cstring("."));
        string_builder_u8_append(&spine_item_builder, string_u8_from_cstring("<itemref idref=\""));
        string_builder_u8_append(&spine_item_builder, id);
        string_builder_u8_append(&spine_item_builder, string_u8_from_cstring("\"/>\n"));

        string_builder_u8_append(spine_builder, string_builder_u8_to_string(&spine_item_builder));
}

void *reponse_notify_callback(RequestData *request_data, void *args) {
        WorkQueueEntry queue_entry = {};
        queue_entry.callback = process_response_callback;
        queue_entry.callback_args = request_data;

        begin_producer(&work_queue);
        enqueue_work_queue_entry(&work_queue, queue_entry);
        end_producer(&work_queue);

        complete_past_writes_before_future_reads();

        InterlockedDecrement(&work_queue.requests_in_flight);

        return 0;
}

void process_url_and_send_request(AppState *app_state, StringBuilderU8 *manifest_builder,
                                  StringBuilderU8 *spine_builder, StringU8 url)
{
        StringU8 resource_url = get_resource_from_full_http_address(url);

        uint64_t index_of_dot = 0;
        for (auto i = url.length - 1; i >= 0; --i) {
                        if (url.content[i] == '.') {
                        index_of_dot = i;
                        break;
                        }
        }

        RequestData *request_data = (RequestData *)arena_alloc(
                &app_state->main_arena, sizeof(*request_data));
        request_data->resource_url = (char *)resource_url.content;
        request_data->resource_url_length = resource_url.length;

        request_data->headers = (char *)app_state->user_cookie.content;
        request_data->headers_length = app_state->user_cookie.length;

        StringU8 file_extension = string_slice_length(url, index_of_dot + 1);

        StringU8 filepath = {};
        if (file_extension == "html" || file_extension == "xhtml") {
                        request_data->type = RequestType::HTML;
                        filepath = create_download_filepath_from_url_end(
                                &app_state->main_arena, resource_url,
                                app_state->output_dir);
                        create_spine_string_from_filepath_and_append_to_builder(
                                &app_state->temp_arena, spine_builder,
                                filepath);

        } else if (file_extension == "png" || file_extension == "jpg") {
                        request_data->type = RequestType::IMAGE;
                        filepath = get_download_path_from_filename(
                                &app_state->main_arena, resource_url,
                                app_state->output_dir);

                        for (auto i = 0; i < filepath.length; ++i) {
                        if (filepath.content[i] == ':') {
                                filepath.content[i] = '-';
                        }
                        }

                        request_data->type = RequestType::IMAGE;

        } else if (file_extension == "css") {
                        request_data->type = RequestType::CSS;
                        filepath = create_download_filepath_from_url_end(
                                &app_state->main_arena, resource_url,
                                app_state->output_dir);

        } else if (file_extension == "otf") {
                        request_data->type = RequestType::OTF;
                        filepath = create_download_filepath_from_url_end(
                                &app_state->main_arena, resource_url,
                                app_state->output_dir);
        } else {
                        request_data->type = RequestType::OTHER;
                        filepath = create_download_filepath_from_url_end(
                                &app_state->main_arena, resource_url,
                                app_state->output_dir);
        }

        if (request_data->type != RequestType::OTHER) {
                        create_manifest_item_from_filepath_and_append_to_builder(
                                &app_state->temp_arena, manifest_builder,
                                filepath, request_data->type);
        }

        send_http_get_and_register_response_callback(&app_state->connection,
                                                     reponse_notify_callback,
                                                     request_data, &filepath);

        complete_past_writes_before_future_reads();
        InterlockedIncrement(&work_queue.requests_in_flight);
        arena_clear(&app_state->temp_arena);
}

struct ResponseProcessingData {
        PlatformRequest request;
        StringU8 filepath;
        RequestType type;
};

void *process_response_callback(void *args) {
        ResponseProcessingData *response_data = (ResponseProcessingData *)args;
        Arena *thread_arena = &thread_local_arena;

        StringU8 response_body = {};

        void *buffer_ptr = (char *)thread_arena->memory + thread_arena->size;
        response_body.length = read_request_into_buffer(response_data->request, buffer_ptr);
        response_body.content = (uint8_t *)buffer_ptr;
        thread_arena->size += response_body.length;

        StringU8 filepath = response_data->filepath;

        BOOL ok;

        switch (response_data->type) {
        case RequestType::HTML: {
                // create the file and put the response body in the file
                PlatformFileHandle file_handle = {};

                if (platform_create_file(&file_handle, (char *)filepath.content)) {
                        fprintf(stderr, "Error Creating File\n");
                }

                StringU8 src_match = string_u8_from_cstring("src=\"");
                StringU8 image = string_u8_view_from_match_end(response_body, src_match);

                while (image.length) {
                        for (int i = 0; i < image.length; ++i) {
                                if (image[i] == '"') {
                                        while (image[++i] != '"') {
                                                if (image.content[i] == ':') {
                                                        image.content[i] = '-';
                                                }
                                        }

                                        break;
                                }
                        }

                        // delete first forward slash from image url
                        uint64_t first_forward_slash_index = image.content - response_body.content + 1;
                        if (response_body[first_forward_slash_index] == '/') {
                                response_body.length -= 1;
                                for (int i = first_forward_slash_index; i < response_body.length; ++i) {
                                        response_body.content[i] = response_body.content[i + 1];
                                }
                        }

                        image = string_u8_view_from_match_end(image, src_match);
                }

                TidyBuffer output = { 0 };
                TidyBuffer input = {};
                TidyBuffer errbuf = { 0 };

                input.bp = response_body.content;
                input.size = response_body.length;
                TidyDoc tdoc = tidyCreate(); // Initialize "document"
                tidyOptSetBool(tdoc, TidyXhtmlOut, yes); // Convert to XHTML
                tidySetErrorBuffer(tdoc, &errbuf);
                int rc = tidyParseBuffer(tdoc, &input); // Parse the input
                if (rc >= 0)
                        rc = tidyCleanAndRepair(tdoc); // Tidy it up!
                if (rc >= 0)
                        rc = tidyRunDiagnostics(tdoc); // Kvetch
                if (rc >= 0)
                        rc = tidySaveBuffer(tdoc, &output); // Pretty Print

                if (rc < 0) {
                        printf("A severe error (%d) occurred.\n", rc);
                        break;
                }


                uint64_t bytes_written = platform_write_entire_file(&file_handle, (char *)output.bp, output.size);

                tidyBufFree(&output);
                tidyRelease(tdoc);

                if (!bytes_written) {
                        fprintf(stderr, "couldn't write file\n");
                        break;
                }

                assert(bytes_written == output.size);

        } break;
        case RequestType::IMAGE: {



                PlatformFileHandle file_handle = {};
                bool ok = platform_create_file(&file_handle, (char *)filepath.content);

                DWORD bytes_written = 0;
                bytes_written = platform_write_entire_file(&file_handle, (char *)response_body.content,
                               response_body.length);

                if (bytes_written == 0) {
                        fprintf(stderr, "couldn't write file\n");
                } else {
                        assert(bytes_written == response_body.length);
                }

        } break;

        default: {
                PlatformFileHandle file_handle = {};
                bool ok = platform_create_file(&file_handle, (char *)filepath.content);
                DWORD bytes_written = 0;
                platform_write_entire_file(&file_handle, (char *)response_body.content, response_body.length);
        } break;
        }

        fprintf(stderr, " url, %.*s\n", response_data->filepath.length,
                (LPCSTR)response_data->filepath.content);

        arena_clear(thread_arena);
        return 0;
}

