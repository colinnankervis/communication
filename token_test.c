/* Length check and REJECT echo. The same helpers take_command calls. */
#include "view/view.h"

#include <stdio.h>
#include <string.h>

static int fails;

static void expect(int cond, const char *msg)
{
	if (cond)
		return;
	fprintf(stderr, "fail: %s\n", msg);
	fails++;
}

int main(void)
{
	struct proto_action cmd;
	struct proto_view_rejection rej;
	const char token[] = "player:1";
	uint16_t n = (uint16_t)(sizeof token - 1u);

	expect(sizeof(struct proto_action) == 104u, "action size");
	expect(sizeof(struct proto_view_rejection) == 72u, "reject size");
	expect(sizeof(struct proto_view_result) == 120u, "result size");
	expect(sizeof(struct proto_view_delta) == 56u, "delta size");
	expect(sizeof(struct proto_delta_op) == 8u, "delta op size");
	expect(!proto_resume_token_ok(0), "zero rejected");
	expect(!proto_resume_token_ok(65), "over rejected");
	expect(proto_resume_token_ok(1), "one accepted");
	expect(proto_resume_token_ok(8), "eight accepted");
	expect(proto_resume_token_ok(64), "max accepted");

	memset(&cmd, 0, sizeof cmd);
	cmd.action_id = 5;
	cmd.token_len = 0;
	proto_view_reject_echo(&rej, (uint16_t)PROTO_VIEW_REJECT_BAD_FIELD, cmd.action_id, &cmd);
	expect(rej.reason == (uint16_t)PROTO_VIEW_REJECT_BAD_FIELD, "zero reason");
	expect(rej.token_len == 0, "zero echo len");
	expect(rej.action_id == 5u, "zero action");
	expect(rej.resume_token[0] == 0, "zero echo bytes");

	memset(&cmd, 0, sizeof cmd);
	cmd.token_len = 65;
	memset(cmd.resume_token, 'a', PROTO_RESUME_TOKEN_MAX);
	proto_view_reject_echo(&rej, (uint16_t)PROTO_VIEW_REJECT_BAD_FIELD, 9, &cmd);
	expect(rej.token_len == 65, "over echo len");
	expect(rej.resume_token[0] == 'a' && rej.resume_token[63] == 'a', "over bytes");

	memset(&cmd, 0, sizeof cmd);
	cmd.action_id = 9;
	cmd.token_len = n;
	memcpy(cmd.resume_token, token, n);
	proto_view_reject_echo(&rej, (uint16_t)PROTO_VIEW_REJECT_NOT_ALLOWED, cmd.action_id, &cmd);
	expect(rej.token_len == n, "token echo len");
	expect(memcmp(rej.resume_token, token, n) == 0, "token echo bytes");
	expect(rej.resume_token[n] == 0, "token echo tail");
	expect(rej.action_id == 9u, "token action");

	proto_view_reject_echo(&rej, (uint16_t)PROTO_VIEW_REJECT_BAD_FIELD, 0, NULL);
	expect(rej.token_len == 0 && rej.resume_token[0] == 0, "null command");

	{
		const char sample[] =
			"(:capability-request :schema-version 1 :sim-tick 4 :seq 3 "
			":agent-id 2147483649 :world-version 0 :agent-version 1 :expiry 12 "
			":affordance-id move-to :arguments (:target 200) :preconditions () "
			":constraints () :resume-token \"haul/gather-and-deliver:1:request-travel\" "
			":sketch-id \"haul/gather-and-deliver\" :cursor \"request-travel\")\n";
		uint8_t big[1025];
		uint8_t bad[1];

		expect(!proto_capability_bytes_ok(NULL, 1), "null bytes");
		expect(!proto_capability_bytes_ok((const uint8_t *)sample, 0), "zero length");
		memset(big, 'a', sizeof big);
		expect(!proto_capability_bytes_ok(big, 1025), "length 1025");
		bad[0] = 0x01;
		expect(!proto_capability_bytes_ok(bad, 1), "byte 0x01");
		expect(proto_capability_bytes_ok((const uint8_t *)sample,
						 (uint32_t)(sizeof sample - 1u)),
		       "sample packet");
	}

	if (fails != 0) {
		fprintf(stderr, "%d checks failed\n", fails);
		return 1;
	}
	return 0;
}
