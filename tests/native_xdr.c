#include <assert.h>
#include <limits.h>
#include <rpc/rpc.h>
#include <rpc/xdr_inline.h>
#include <rpc/xdr_ioq.h>

static bool element(XDR *xdrs, void *value)
{
	return xdr_u_int(xdrs, value);
}

static void decode_unbounded_array(unsigned count)
{
	uint32_t wire[] = {htonl(count), htonl(42)};
	XDR stream;
	char *values = NULL;
	u_int size = UINT_MAX;

	xdrmem_ncreate(&stream, (char *)wire, sizeof(wire), XDR_DECODE);
	assert(xdr_array(&stream, &values, &size, UINT_MAX,
			 sizeof(u_int), element));
	assert(size == count);
	if (count) {
		assert(((u_int *)values)[0] == 42);
		XDR freeing = {.x_op = XDR_FREE};
		assert(xdr_array(&freeing, &values, &size, UINT_MAX,
				 sizeof(u_int), element));
		assert(values == NULL);
	} else {
		assert(values == NULL);
	}
}

static void reject_invalid_array_size(void)
{
	uint32_t wire[] = {htonl(UINT_MAX)};
	XDR stream;
	char *values = NULL;
	u_int size = 0;

	xdrmem_ncreate(&stream, (char *)wire, sizeof(wire), XDR_DECODE);
	assert(!xdr_array(&stream, &values, &size, UINT_MAX,
			  sizeof(u_int), element));
	assert(values == NULL);
	assert(size == 0);
	xdrmem_ncreate(&stream, (char *)wire, sizeof(wire), XDR_DECODE);
	assert(!xdr_array(&stream, &values, &size, UINT_MAX, 0, element));
	assert(values == NULL);
}


static unsigned string_allocations;
static mem_1_size_t original_malloc;

static void *count_string_allocation(size_t size, const char *file,
				     int line, const char *function)
{
	++string_allocations;
	return original_malloc(size, file, line, function);
}

static void reject_string_allocation_overflow(void)
{
	uint32_t wire = htonl(UINT_MAX);
	XDR stream;
	char *value = NULL;
	xdrmem_ncreate(&stream, (char *)&wire, sizeof(wire), XDR_DECODE);
	original_malloc = __ntirpc_pkg_params.malloc_;
	__ntirpc_pkg_params.malloc_ = count_string_allocation;
	bool decoded = xdr_string(&stream, &value, UINT_MAX);
	__ntirpc_pkg_params.malloc_ = original_malloc;
	assert(!decoded);
	assert(value == NULL);
	assert(string_allocations == 0);

	/* The empty string still needs one byte for its terminating NUL. */
	wire = 0;
	xdrmem_ncreate(&stream, (char *)&wire, sizeof(wire), XDR_DECODE);
	assert(xdr_string(&stream, &value, UINT_MAX));
	assert(value != NULL && value[0] == '\0');
	XDR freeing = {.x_op = XDR_FREE};
	assert(xdr_string(&freeing, &value, UINT_MAX));
	assert(value == NULL);
}

static void decode_fragmented_units(const size_t *sizes, size_t count,
				    bool unaligned, bool truncated)
{
	const uint32_t values[] = {0x01234567, 0x89abcdef, 0xfedcba98};
	const uint32_t wire[] = {htonl(values[0]), htonl(values[1]),
				 htonl(values[2])};
	const unsigned char *data = (const unsigned char *)wire;
	struct xdr_ioq *queue = xdr_ioq_create(0, 0, UIO_FLAG_BUFQ);
	XDR *stream = queue->xdrs;

	for (size_t i = 0; i < count; ++i) {
		struct xdr_ioq_uv *uv = xdr_ioq_uv_create(sizes[i],
						       UIO_FLAG_FREE);
		memcpy(uv->v.vio_tail, data, sizes[i]);
		uv->v.vio_tail += sizes[i];
		data += sizes[i];
		TAILQ_INSERT_TAIL(&queue->ioq_uv.uvqh.qh, &uv->uvq, q);
		++queue->ioq_uv.uvqh.qcount;
	}
	xdr_ioq_reset(queue, 0);
	stream->x_op = XDR_DECODE;

	uint32_t value;
	assert(XDR_GETUINT32(stream, &value) && value == values[0]);
	assert(XDR_GETPOS(stream) == 4);
	if (unaligned)
		assert(xdr_inline_decode(stream, BYTES_PER_XDR_UNIT) == NULL);
	if (truncated) {
		assert(!XDR_GETUINT32(stream, &value));
		assert(value == values[0]);
		assert(XDR_GETPOS(stream) == 7);
	} else {
		assert(XDR_GETUINT32(stream, &value) && value == values[1]);
		assert(XDR_GETPOS(stream) == 8);
		assert(XDR_GETUINT32(stream, &value) && value == values[2]);
		assert(XDR_GETPOS(stream) == 12);
	}
	XDR_DESTROY(stream);
}

int main(void)
{
	decode_unbounded_array(0);
	decode_unbounded_array(1);
	reject_invalid_array_size();
	reject_string_allocation_overflow();
	for (size_t split = 1; split < BYTES_PER_XDR_UNIT; ++split)
		decode_fragmented_units((size_t[]){split, 12 - split}, 2,
				       true, false);
	decode_fragmented_units((size_t[]){1, 1, 1, 9}, 4, true, false);
	decode_fragmented_units((size_t[]){4, 8}, 2, false, false);
	decode_fragmented_units((size_t[]){2, 3, 2}, 3, false, true);
	return 0;
}
