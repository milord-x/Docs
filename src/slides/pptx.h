#pragma once
#include "model.h"
#include <libxml/tree.h>

SlSlide *sl_pptx_new_slide(SlPres *p, SlSlide *after);
SlSlide *sl_pptx_new_slide_with(SlPres *p, const char *layout_part);
void     sl_pptx_number_like(SlPres *p, SlSlide *slide, const SlSlide *like);
int      sl_pptx_n_layouts(SlPres *p);
void     sl_pptx_layout(SlPres *p, int i, const char **part, const char **name, const char **type);
void     sl_pptx_set_level(SlPres *p, const SlSlide *slide, const SlShape *sh, SlPara *pa, int level);
SlShape *sl_pptx_parse_shape(SlPres *p, const SlSlide *slide, const char *xml);
gboolean sl_pptx_color(SlPres *p, const SlSlide *slide, xmlNodePtr parent, SlColor *out);
SlText  *sl_pptx_text(SlPres *p, const SlSlide *slide, const char *xml, const char *ns);
SlShape *sl_pptx_new_table(SlPres *p, const SlSlide *slide, int rows, int cols);
void     sl_pptx_init_run(SlPres *p, SlRun *r);
GBytes  *sl_pptx_clip_make(SlPres *p, const char *src, const SlSlide *slide, int index);
SlShape *sl_pptx_clip_paste(SlPres *p, SlSlide *slide, GBytes *clip);
GBytes    *sl_pptx_slides_make(SlPres *p, const char *src, GPtrArray *slides);
GPtrArray *sl_pptx_slides_paste(SlPres *p, GBytes *clip);
void       sl_xml_rescale(xmlNodePtr root, double k, double dx, double dy);
void     sl_shape_flatten(SlShape *sh);
char    *sl_pptx_child_xml(const char *xml, int n);
gboolean sl_pptx_write(SlPres *p, const char *src, const char *dst, GError **error);

char    *sl_part_resolve(const char *base_part, const char *target);
char    *sl_part_rels(const char *part);
char    *sl_xml_para_text(xmlNodePtr a_p);
gboolean sl_rel_copied(const char *type);
char    *sl_xml_node_string(xmlNodePtr node);
