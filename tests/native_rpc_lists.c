/* Exercise the actual list codecs at a small boundary, including the
 * partial list a caller must be able to free after a failed decode. */
#include "config.h"
#include <assert.h>
#include <rpc/rpc.h>
#include "../vendor/ntirpc/src/rpc_com.h"
_Static_assert(RPC_MAX_LIST_ENTRIES == 1048576, "unexpected RPC list limit");
#undef RPC_MAX_LIST_ENTRIES
#define RPC_MAX_LIST_ENTRIES 2
#include "../vendor/ntirpc/src/pmap_prot2.c"
#include "../vendor/ntirpc/src/rpcb_prot.c"

static void check_list(xdrproc_t codec, size_t words)
{
	/* Each node has a presence word followed by zero scalars or empty
	 * strings. The final zero word terminates the list. */
	uint32_t wire[3 * 6 + 1] = {0};
	uint32_t encoded[3 * 6 + 1] = {0};
	XDR stream;
	void *head = NULL;
	size_t limit = RPC_MAX_LIST_ENTRIES * words;
	size_t prefix = (limit + 1) * sizeof(*wire);

	wire[0] = wire[words] = htonl(1);
	xdrmem_ncreate(&stream, (char *)wire, prefix, XDR_DECODE);
	assert(codec(&stream, &head));
	assert(head && XDR_GETPOS(&stream) == prefix);
	assert(xdr_nfree(codec, &head) && !head);

	wire[limit] = htonl(1);
	xdrmem_ncreate(&stream, (char *)wire, sizeof(wire), XDR_DECODE);
	assert(!codec(&stream, &head));
	assert(head && XDR_GETPOS(&stream) == prefix);

	/* Only the first two nodes may have been allocated. */
	xdrmem_ncreate(&stream, (char *)encoded, sizeof(encoded), XDR_ENCODE);
	assert(codec(&stream, &head));
	assert(XDR_GETPOS(&stream) == prefix && encoded[limit] == 0);
	assert(!memcmp(wire, encoded, limit * sizeof(*wire)));
	assert(xdr_nfree(codec, &head) && !head);
}

int main(void)
{
	check_list((xdrproc_t)xdr_pmaplist, 5);
	check_list((xdrproc_t)xdr_rpcblist_ptr, 6);
	check_list((xdrproc_t)xdr_rpcb_entry_list_ptr, 6);
	return 0;
}
