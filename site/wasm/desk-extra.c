void desk_trick(Desk *d, int act, double t) {
  if (d->away || act <= ACT_NONE || act >= ACT_N) return;
  stop(d, t);
  d->touched = t;
  d->flip_act = FALSE; d->next = act;
  begin(d, act, t);
}
int desk_x(const Desk *d) { return (int)d->x; }
