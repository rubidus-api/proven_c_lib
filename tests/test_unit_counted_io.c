/* SPDX-License-Identifier: MIT */
#include "proven/console.h"
#include "proven_test.h"
#include <string.h>
#include <limits.h>

#define CHECK(expr) PROVEN_TEST_ASSERT((expr), #expr, "Check the counted I/O boundary and the first failed operation.")

static proven_field_size_t point(proven_mem_mut_t b, const proven_field_spec_t *s, const void *obj) {
    const proven_u32 *xy=obj;
    if (s->kind) return (proven_field_size_t){.err=PROVEN_ERR_INVALID_FORMAT};
    proven_byte_t tmp[21];
    proven_fmt_cursor_t f=proven_fmt_begin((proven_mem_mut_t){tmp,sizeof tmp},PROVEN_LIT("{},{}"));
    proven_fmt_u32(&f,xy[0]);
    proven_fmt_u32(&f,xy[1]);
    proven_result_mem_view_t r=proven_fmt_finish(&f);
    if (r.err) return (proven_field_size_t){.err=r.err};
    if (r.value.size>b.size) return (proven_field_size_t){PROVEN_ERR_OUT_OF_BOUNDS,0,r.value.size,0};
    memcpy(b.ptr,tmp,r.value.size);
    return (proven_field_size_t){PROVEN_OK,r.value.size,r.value.size,0};
}

typedef struct { unsigned calls; proven_err_t error; } sink_t;
static proven_result_size_t partial(void *ctx, proven_mem_view_t v) {
    sink_t *s=ctx;
    ++s->calls;
    return (proven_result_size_t){.err=s->calls==2 ? s->error : PROVEN_OK,.value=v.size>2 ? 2 : v.size};
}
static proven_err_t fail_flush(void *ctx) {
    ++((sink_t *)ctx)->calls;
    return PROVEN_ERR_IO;
}
static proven_result_size_t over(void *ctx, proven_mem_view_t v) {
    (void)ctx;
    return (proven_result_size_t){.value=v.size+1};
}
static proven_result_size_t broken(void *ctx, proven_mem_mut_t dst) {
    if (ctx) ++*(unsigned *)ctx;
    if (dst.size < 3) return (proven_result_size_t){.err=PROVEN_ERR_IO};
    memcpy(dst.ptr,ctx ? "abc" : "a\nb",3);
    return (proven_result_size_t){.err=PROVEN_ERR_IO,.value=3};
}

int main(void) {
    PROVEN_TEST_SUITE("test_unit_counted_io","Counted records, borrowed fields and progress.","Inspect byte_io, format, record and console.");
    proven_byte_t b[96], in[64], saved[33];
    proven_mem_mut_t dst={b,sizeof b};
    proven_size_t n=12;
    b[0]=0xee;
    CHECK(proven_put_i32((proven_mem_mut_t){b,10},INT32_MIN,&n)==PROVEN_ERR_OUT_OF_BOUNDS && n==0 && b[0]==0xee);
    CHECK(!proven_put_i32(dst,INT32_MIN,&n) && n==11);
    proven_i32 i=0;
    CHECK(!proven_get_i32((proven_mem_view_t){b,n},&i) && i==INT32_MIN);
    CHECK(proven_get_i32(proven_mem_view_from_u8(PROVEN_LIT("2147483648")),&i)==PROVEN_ERR_OVERFLOW && i==INT32_MIN);
    proven_field_t a[]={PROVEN_FIELD(3u),PROVEN_FIELD(42u)};
    proven_result_mem_view_t r=proven_format_args(dst,PROVEN_LIT("{1}:{0}:{1:x}"),a,2);
    CHECK(!r.err && r.value.size==7 && !memcmp(b,"42:3:2a",7));
    CHECK(proven_format_args(dst,PROVEN_LIT("{} {0}"),a,2).err==PROVEN_ERR_INVALID_FORMAT);
    CHECK(proven_format_args(dst,PROVEN_LIT("{2}"),a,2).err==PROVEN_ERR_INVALID_ARG);
    CHECK(proven_format_args(dst,PROVEN_LIT("{99999999999999999999999999999}"),a,2).err==PROVEN_ERR_OVERFLOW);
    CHECK(proven_format_args(dst,PROVEN_LIT("{}"),a,2).err==PROVEN_ERR_INVALID_ARG);
    CHECK(!proven_format_args(dst,PROVEN_LIT("{{}}"),NULL,0).err && !memcmp(b,"{}",2));
    proven_fmt_cursor_t f=proven_fmt_begin(dst,PROVEN_LIT("{0}"));
    proven_fmt_u32(&f,1);
    CHECK(proven_fmt_finish(&f).err==PROVEN_ERR_INVALID_FORMAT);
    const proven_byte_t pat[]={'{','}',0,'{','}'};
    f=proven_fmt_begin((proven_mem_mut_t){b,4},(proven_u8str_view_t){pat,sizeof pat});
    proven_fmt_u32(&f,3);
    proven_fmt_u32(&f,42);
    CHECK(!proven_fmt_finish(&f).err && !memcmp(b,"3\0""42",4));
    proven_u32 xy[]={3,7};
    proven_field_t args[]={PROVEN_FIELD(-12),proven_field_external(point,xy),PROVEN_FIELD(PROVEN_LIT("A\xc3\xa9"))};
    r=proven_format_args(dst,PROVEN_LIT("{:05} {:>4} {:.2}"),args,3);
    CHECK(!r.err && r.value.size==12 && !memcmp(b,"-0012  3,7 A",12));
    proven_u32 parsed[2]={0};
    proven_dest_t pair[]={PROVEN_DEST(parsed),PROVEN_DEST(parsed+1)};
    CHECK(!proven_parse_args(PROVEN_LIT("3,7"),PROVEN_LIT("{},{}"),pair,2) && parsed[0]==3 && parsed[1]==7);

    const proven_u8str_view_t lines=PROVEN_LIT("Mina 27\nAda x\nA 1 extra\n01234567890123456789012345678901 5\n012345678901234567890123456789012 6\n");
    proven_reader_view_t reader;
    proven_writer_buf_t out={.buf=dst};
    proven_byte_t scratch[64];
    proven_console_t io=proven_console_attach(proven_reader_from_view(&reader,lines),proven_writer_from_buffer(&out),
        (proven_mem_mut_t){in,sizeof in},(proven_mem_mut_t){scratch,sizeof scratch});
    proven_u8str_view_t view;
    proven_u32 age=0;
    proven_u8str_t alias=proven_u8str_borrow(in+40,20);
    CHECK(proven_scanln(&io,"{} {}",&alias,&age)==PROVEN_ERR_INVALID_ARG && !io.started);
    alias=proven_u8str_borrow(scratch,32);
    CHECK(proven_scanln(&io,"{} {}",&alias,&age)==PROVEN_ERR_INVALID_ARG && !io.started);
    CHECK(!proven_scanln(&io,"{} {}",&view,&age) && view.ptr==in && view.size==4 && age==27);
    CHECK(!proven_printf(&io,"Hello {} {}",view,age++) && age==28 && out.len==13 && !memcmp(b,"Hello Mina 27",13));
    memset(saved,0xee,sizeof saved);
    proven_u8str_t name=proven_u8str_borrow(saved,32);
    CHECK(proven_scanln(&io,"{} {}",&name,&age)==PROVEN_ERR_INVALID_ARG && age==28 && saved[0]==0xee);
    CHECK(proven_scanln(&io,"{} {}",&name,&age)==PROVEN_ERR_INVALID_ARG && age==28 && saved[0]==0xee);
    CHECK(!proven_scanln(&io,"{} {}",&name,&age) && age==5 && name.internal.len==32 && saved[32]==0xee);
    CHECK(proven_scanln(&io,"{} {}",&name,&age)==PROVEN_ERR_OUT_OF_BOUNDS && age==5 && name.internal.len==32);
    CHECK(proven_scanln(&io,"{} {}",&name,&age)==PROVEN_ERR_EOF && !memcmp(saved,"0123456789",10));
    proven_dest_t dup[]={PROVEN_DEST(&age),PROVEN_DEST(&age)};
    CHECK(proven_parse_args(PROVEN_LIT("1 2"),PROVEN_LIT("{} {}"),dup,2)==PROVEN_ERR_INVALID_ARG && age==5);

    sink_t sink={.error=PROVEN_ERR_IO};
    proven_writer_t w={&sink,partial,NULL};
    io=proven_console_attach((proven_reader_t){0},w,(proven_mem_mut_t){0},dst);
    CHECK(proven_printf(&io,"abcdef")==PROVEN_ERR_IO && io.accepted==4 && sink.calls==2);
    CHECK(proven_printf(&io,"again")==PROVEN_ERR_IO && sink.calls==2);
    w.write_fn=over;
    CHECK(proven_writer_write_partial(w,proven_mem_view_from_u8(PROVEN_LIT("A"))).err==PROVEN_ERR_INVALID_STATE);
    w=(proven_writer_t){&sink,partial,fail_flush};
    proven_writer_buffered_t state;
    proven_writer_t bw=proven_writer_buffered(&state,w,dst);
    CHECK(!proven_buffered_write(&state,proven_mem_view_from_u8(PROVEN_LIT("q"))).err && !state.err && state.len==1);
    CHECK(proven_writer_flush(bw)==PROVEN_ERR_IO && proven_writer_flush(bw)==PROVEN_ERR_IO && sink.calls==4);
    io=proven_console_attach((proven_reader_t){NULL,broken},w,(proven_mem_mut_t){in,sizeof in},dst);
    CHECK(!proven_scanln(&io,"{}",&view) && view.size==1 && *view.ptr=='a');
    CHECK(proven_scanln(&io,"{}",&view)==PROVEN_ERR_IO);
    proven_reader_buffered_t input;
    proven_reader_t br=proven_reader_buffered(&input,proven_reader_from_view(&reader,lines),(proven_mem_mut_t){in,sizeof in});
    CHECK(!proven_buffered_read(&input,(proven_mem_mut_t){b,1}).err && b[0]=='M');
    CHECK(!proven_reader_read(br,(proven_mem_mut_t){b,1}).err && b[0]=='i');
    unsigned reads=0;
    io=proven_console_attach((proven_reader_t){&reads,broken},w,(proven_mem_mut_t){in,3},dst);
    CHECK(proven_scanln(&io,"{}",&view)==PROVEN_ERR_IO && reads==1);
    PROVEN_TEST_PASS("Counted I/O checks passed.");
    return 0;
}
