#define CACHE_LINE_SIZE (64)
#define WIN32_LEAN_AND_MEAN

#include <stdint.h>
#include "utils.h"

#define REQUEST_TYPE(e, c, s)
#define ALL_REQUEST_TYPES \
        REQUEST_TYPE(HTML, RequestType::HTML, "html") \
        REQUEST_TYPE(IMAGE, RequestType::IMAGE, "image")       \
        REQUEST_TYPE(CSS, RequestType::CSS, "css") \
        REQUEST_TYPE(OTF, RequestType::OTF, "otf") \
        REQUEST_TYPE(OTHER, RequestType::OTHER, "other") \

#undef REQUEST_TYPE

enum class RequestType {
#define REQUEST_TYPE(e, c, s) e,
        ALL_REQUEST_TYPES
#undef REQUEST_TYPE
};

typedef void *(WorkQueueFunc)(void *);
typedef uint32_t bool32_t;

// PLATFROM PROVIDDES TO APP
struct WorkQueueEntry {
        WorkQueueFunc *callback;
        void *callback_args;
};

struct PlatformRequest {
        RequestHandle request_handle;
};

struct PlatformConnection {
       ConnectionHandle connection_handle;
};

struct PlatformFileHandle {
        FileHandle file_handle;
};

struct RequestData {
        PlatformRequest request;
        char *resource_url;
        uint32_t resource_url_length;
        char *headers;
        uint32_t headers_length;
        RequestType type;
};

typedef void *(ResponseNotifyFunc)(RequestData *response_data, void *args);

struct WorkQueue {
        WorkQueueEntry *requests;
        uint64_t requests_capacity;
        alignas(CACHE_LINE_SIZE) volatile uint64_t head;
        alignas(CACHE_LINE_SIZE) volatile uint64_t tail;
        alignas(CACHE_LINE_SIZE) volatile uint64_t completion_count;
        volatile uint64_t producer_count;
        volatile uint64_t requests_in_flight;
        bool32_t start_work;
};

struct AppState {
        StringU8 user_cookie;
        PlatformConnection connection;
        Arena main_arena;
        Arena temp_arena;
        StringU8 book_id;
        StringU8 output_dir;
};

void enqueue_work_queue_entry(WorkQueue *wq, WorkQueueEntry entry);
void inline begin_producer(WorkQueue *wq);
void inline end_producer(WorkQueue *wq);
void dequeue_work_queue_entry(WorkQueue *wq);
void inline work_queue_start_work(WorkQueue *wq);

uint64_t platform_write_entire_file(PlatformFileHandle *handle, char *buffer, uint64_t buffer_size);
bool platform_create_file(PlatformFileHandle *handle, const char *filepath);
void platform_close_file_handle(PlatformFileHandle *handle);


void work_queue_worker_work();
void *process_response_callback(void *);
uint32_t read_request_into_buffer(PlatformRequest request, void *buffer);
void send_http_get_and_register_response_callback(PlatformConnection *connection,
                                                  ResponseNotifyFunc *callback_on_response, 
                                                  RequestData *data, void *args);
