///
//     Minotaur -- It's only 1/2 bull
//
//     (C)opyright 2010 - 2025 The Minotaur Team.
//

/**
 * \file RecipHandler.cpp
 * \brief Implement the handler for functions of type
 * y = 1/x.
 * \author Neeraj Kumar, IIT Bombay
 */

#include <cmath>
#include <iostream>
#include <algorithm>
#include <map>
#include <limits>
#include <stdexcept>
#include "MinotaurConfig.h"
#include "Branch.h"
#include "BrVarCand.h"
#include "Environment.h"
#include "RecipHandler.h"
#include "Function.h"
#include "LinMods.h"
#include "LinConMod.h"
#include "Constraint.h"
#include "Logger.h"
#include "Node.h"
#include "QuadraticFunction.h"
#include "Relaxation.h"
#include "SolutionPool.h"
#include "Variable.h"
using namespace Minotaur;

const std::string RecipHandler::me_ = "RecipHandler: ";

RecipHandler::RecipHandler(EnvPtr env, ProblemPtr problem)
  : pStats_(),
    sStats_(),
    tMin_(1e-3),
    tMax_(1e6),
    eTol_(1e-5),
    p_(problem),
    log_(env->getLogger()),
    timer_(env->getTimer()),
    relTime_(0.0)
{
  setModFlags(true, true);
}


RecipHandler::~RecipHandler()
{
  for (RecipConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    delete *it;
  }
}

void RecipHandler::addConstraint(ConstraintPtr newcon, ConstVariablePtr ivar,
                                 ConstVariablePtr ovar, char)
{
  Handler::addConstraint(newcon);
  consd_.push_back(new RecipCons(newcon, ivar, ovar));
}

bool RecipHandler::isInt_(VariablePtr v) const
{
  const VariableType t = v->getType();
  return t == Integer || t == ImplInt || t == Binary || t == ImplBin;
}

void RecipHandler::roundIntBnds_(VariablePtr v, double &lb, double &ub)
{
  if (isInt_(v)) {
    if (std::isfinite(lb)) {
      const double n = std::round(lb);
      lb = std::abs(lb - n) <= eTol_ ? n : std::ceil(lb);
    }
    if (std::isfinite(ub)) {
      const double n = std::round(ub);
      ub = std::abs(ub - n) <= eTol_ ? n : std::floor(ub);
    }
  }
}

void RecipHandler::applyNodeBnds_(VariablePtr v, ProblemPtr p, double lb,
                                  double ub, ModVector &mods, bool *changed)
{
  if (lb > v->getLb()) {
    VarBoundModPtr mod = new VarBoundMod(v, Lower, lb);
    mod->applyToProblem(p);
    mods.push_back(mod);
    *changed = true;
  }
  if (ub < v->getUb()) {
    VarBoundModPtr mod = new VarBoundMod(v, Upper, ub);
    mod->applyToProblem(p);
    mods.push_back(mod);
    *changed = true;
  }
}

void RecipHandler::recipBnds_(double lb, double ub, double &rlb,
                              double &rub) const
{
  // Zero is an open endpoint; avoid reciprocals that overflow.
  const double mx = std::numeric_limits<double>::max();
  const double thr = 1.0 / mx;
  rlb = ub <= thr ? mx : std::max(0.0, std::nextafter(1.0 / ub, -INFINITY));
  rub = lb <= thr ? INFINITY : std::nextafter(1.0 / lb, INFINITY);
}

// With A,B > 0, A*|x| + B/|x| >= 2*sqrt(A*B). Coefficients are scaled to
// survive LinearFunction's small-coefficient filter.
bool RecipHandler::tangentAt_(double x0, double &a, double &b,
                              double &rhs) const
{
  const double v = std::fabs(x0);
  if (!(v >= 1e-12 && v <= 1e12)) {
    return false;
  }
  a = 1024.0 / v;
  b = 1024.0 * v;
  // Use the coefficients actually supplied and round each step downward.
  const double prod = std::nextafter(a * b, 0.0);
  rhs = std::copysign(2.0 * std::nextafter(std::sqrt(prod), 0.0), x0);
  return true;
}

ConstraintPtr RecipHandler::setRow_(RelaxationPtr rel, ConstraintPtr row,
                                    VariablePtr x, VariablePtr y,
                                    LinearFunctionPtr lf, double lb, double ub,
                                    ModVector *mods)
{
  if (!row) {
    return rel->newConstraint(new Function(lf), lb, ub);
  }
  if (row->getLb() == lb && row->getUb() == ub &&
      row->getLinearFunction()->getWeight(x) == lf->getWeight(x) &&
      row->getLinearFunction()->getWeight(y) == lf->getWeight(y)) {
    delete lf;
  } else {
    assert(mods);
    LinConModPtr m = new LinConMod(row, lf, lb, ub);
    m->applyToProblem(rel);
    mods->push_back(m);
  }
  return row;
}

ConstraintPtr RecipHandler::addTangent_(VariablePtr x, VariablePtr y,
                                        double x0, RelaxationPtr rel,
                                        ConstraintPtr row, ModVector *mods)
{
  double lb = -INFINITY, ub = INFINITY;
  double a = 0.0, b = 0.0, rhs = 0.0;
  LinearFunctionPtr lf = new LinearFunction();
  if (tangentAt_(x0, a, b, rhs)) {
    lf->addTerm(x, a);
    lf->addTerm(y, b);
    if (lf->getWeight(x) == a && lf->getWeight(y) == b) {
      (x0 > 0.0 ? lb : ub) = rhs;
    }
  } else {
    lf->addTerm(y, 1.0);
  }
  return setRow_(rel, row, x, y, lf, lb, ub, mods);
}

void RecipHandler::addLin_(RecipCons &cd, RelaxationPtr rel, ModVector *mods)
{
  double a = cd.riv->getLb(), b = cd.riv->getUb();
  int s = (a >= 0.0) ? 1 : (b <= 0.0) ? -1 : 0;
  double p[3] = {1.0, 1.0, 1.0};   // tangent points, as |x|

  // x > 0: y >= tangent; x < 0: y <= tangent. If x straddles 0 no
  // tangent is valid and the rows stay free.
  bool use = (s != 0);

  if (use) {
    double lo = std::min(std::max(s > 0 ? a : -b, tMin_), tMax_);
    double hi = std::min(std::max(s > 0 ? b : -a, lo), tMax_);
    double pad = 0.05 * (hi - lo);
    p[0] = lo;
    p[1] = hi;
    // tangents at lo and hi meet at the harmonic mean, kept 5% inside
    p[2] = std::min(std::max(2.0 * lo * hi / (lo + hi), lo + pad), hi - pad);
  }
  for (int i = 0; i < 3; ++i) {
    cd.linCons[i] = addTangent_(cd.riv, cd.rov, use ? s * p[i] : 0.0, rel,
                                cd.linCons[i], mods);
  }
}

void RecipHandler::addSecant_(RecipCons &cd, RelaxationPtr rel, ModVector *mods)
{
  const double xl = cd.riv->getLb(), xu = cd.riv->getUb();
  const bool pos = xl > 0.0, neg = xu < 0.0;
  double lb = -INFINITY, ub = INFINITY;
  LinearFunctionPtr lf = new LinearFunction();
  lf->addTerm(cd.rov, 1.0);
  if (pos || neg) {
    const double tl = pos ? xl : -xu, tu = pos ? xu : -xl;   // as |x|
    double lo, rhs;
    recipBnds_(tl, tu, lo, rhs);   // valid horizontal bound on this branch
    if (tl >= 1e-12 && tu <= 1e12) {
      const double slope = (1.0 / tl) / tu;
      // Use a flat bound for slopes outside the practical LP range.
      if (slope <= 1e12) lf->addTerm(cd.riv, slope);
      const double a = lf->getWeight(cd.riv);
      if (a > 0.0) {
        // For the stored slope the convex expression attains its maximum
        // at an endpoint. Round both evaluations upward.
        const auto upper = [a](double v) {
          const double inv = std::nextafter(1.0 / v, INFINITY);
          return std::nextafter(std::fma(a, v, inv), INFINITY);
        };
        rhs = std::max(upper(tl), upper(tu));
      }
    }
    if (pos) ub = rhs;
    else lb = -rhs;
  }
  cd.secCon = setRow_(rel, cd.secCon, cd.riv, cd.rov, lf, lb, ub, mods);
}

bool RecipHandler::relaxRecip_(RecipCons &cd, RelaxationPtr rel, bool init, ModVector *mods)
{
  if (init) {
    cd.riv = rel->getVariable(cd.iv->getIndex());
    cd.rov = rel->getVariable(cd.ov->getIndex());
    cd.secCon = nullptr;
    cd.linCons.assign(3, nullptr);
    cd.cutRows.clear();
  }
  const double a = cd.riv->getLb(), b = cd.riv->getUb();
  const double yl = cd.rov->getLb(), yu = cd.rov->getUb();
  // Infinite bounds are open endpoints, never admissible variable values.
  if (a > b || a == INFINITY || b == -INFINITY ||
      yl > yu || yl == INFINITY || yu == -INFINITY ||
      (a == 0.0 && b == 0.0) || (yl == 0.0 && yu == 0.0)) return true;
  if (cd.riv == cd.rov) {
    // x = 1/x has only -1 and +1. Use a single hull row for this case.
    const bool neg = a <= -1.0 && b >= -1.0;
    const bool pos = a <= 1.0 && b >= 1.0;
    if (!neg && !pos) return true;
    LinearFunctionPtr lf = new LinearFunction();
    lf->addTerm(cd.riv, 1.0);
    cd.secCon = setRow_(rel, cd.secCon, cd.riv, cd.rov, lf,
                        neg ? -1.0 : 1.0, pos ? 1.0 : -1.0, mods);
    return false;
  }
  addSecant_(cd, rel, mods);
  addLin_(cd, rel, mods);
  return false;
}


void RecipHandler::relaxInitInc(RelaxationPtr rel, SolutionPool *,
                                bool *is_inf)
{ 
  double stime = timer_->query();
  *is_inf = false;
  for (RecipConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    if (relaxRecip_(**it, rel, true)) {
      *is_inf = true;
      break;
    }
  }
  relTime_ += timer_->query() - stime;
}

void RecipHandler::relaxNodeInc(NodePtr node, RelaxationPtr rel, bool *is_inf)
{ 
  double stime = timer_->query();
  *is_inf = false;
  for (RecipConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    if (!modRel_) continue;
    ModVector mods;
    const bool inf = relaxRecip_(**it, rel, false, &mods);
    for (ModificationPtr mod : mods) {
      node->addRMod(mod);
    }
    if (inf) {
      *is_inf = true;
      break;
    }
  }
  relTime_ += timer_->query() - stime;
}

double RecipHandler::getViol_(const RecipCons &cd, const DoubleVector &x) const
{
  double xval = x[cd.riv->getIndex()];
  double fhat = x[cd.rov->getIndex()];
  if (!std::isfinite(xval) || !std::isfinite(fhat) ||
      xval == 0.0 || fhat == 0.0 || std::signbit(xval) != std::signbit(fhat)) {
    return 1.0;
  }
  // |xy-1|/max(1,xy) on a single sign branch. Decompose powers of two
  // so extreme products never overflow and tiny reciprocals keep their scale.
  int ex, ey;
  double mx = std::frexp(std::fabs(xval), &ex);
  double my = std::frexp(std::fabs(fhat), &ey);
  int e = ex + ey;
  if (e < -54 || e > 56) return 1.0;
  double scaled = std::ldexp(mx, e);
  return std::fabs(std::fma(scaled, my, -1.0)) / std::max(1.0, scaled * my);
}

bool RecipHandler::isFeasible(ConstSolutionPtr sol, RelaxationPtr rel,
                              bool &should_prune, double &inf_meas)
{
  return isFeasible_(sol, rel, should_prune, inf_meas);
}

bool RecipHandler::isFeasible_(ConstSolutionPtr sol, RelaxationPtr rel, bool &should_prune,
                             double &inf_meas)
{
  const double *primal = sol->getPrimal();
  should_prune = false;
  DoubleVector x(primal, primal + rel->getNumVars());
  bool isfeas = true;
  inf_meas = 0.0;

  for (RecipConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    double viol = getViol_(**it, x);
    if (viol > eTol_) {
      isfeas = false;
      inf_meas += viol;
#if SPEW
      log_->msgStream(LogDebug1) << me_ << "Recip constraint violated: ";
      (*it)->con->write(log_->msgStream(LogDebug1));
      log_->msgStream(LogDebug1) << " | Violation = " << viol << std::endl;
#endif
    }
  }
  return isfeas;
}

bool RecipHandler::addCut_(RecipCons &cd, double xval, double yval,
                            RelaxationPtr rel, ModVector &mods)
{
  double a, b, rhs;
  if (cd.riv == cd.rov || !tangentAt_(xval, a, b, rhs) || !std::isfinite(yval)) return false;
  const long double activity = static_cast<long double>(a) * xval +
                               static_cast<long double>(b) * yval;
  const long double gap = xval > 0 ? rhs - activity : activity - rhs;
  if (!(gap > eTol_ * std::fabs(rhs))) return false;
  const auto sameTangent = [&](ConstraintPtr c) {
    return c && (xval > 0 ? c->getLb() : c->getUb()) == rhs &&
           c->getLinearFunction()->getWeight(cd.riv) == a &&
           c->getLinearFunction()->getWeight(cd.rov) == b;
  };
  if (std::any_of(cd.linCons.begin(), cd.linCons.end(), sameTangent) ||
      std::any_of(cd.cutRows.begin(), cd.cutRows.end(), sameTangent)) return false;
  ConstraintPtr row = nullptr;
  for (ConstraintPtr c : cd.cutRows) {
    if (c->getLb() == -INFINITY && c->getUb() == INFINITY) {
      row = c;
      break;
    }
  }
  if (!row) {
    row = addTangent_(cd.riv, cd.rov, 0.0, rel, nullptr);
    cd.cutRows.push_back(row);
  }
  addTangent_(cd.riv, cd.rov, xval, rel, row, &mods);
  return row->getLb() > -INFINITY || row->getUb() < INFINITY;
}

void RecipHandler::separate(ConstSolutionPtr sol, NodePtr, RelaxationPtr rel,
                            CutManager *, SolutionPoolPtr, ModVector &,
                            ModVector &r_mods, bool *sol_found, SeparationStatus *status)
{
  const double *x = sol->getPrimal();
  ++sStats_.iters;
  *sol_found = false;
  *status = SepaContinue;

  for (RecipConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    RecipCons *cd = *it;
    VariablePtr x_var = rel->getRelaxationVar(cd->iv);
    VariablePtr y_var = rel->getRelaxationVar(cd->ov);
    double xval = x[x_var->getIndex()];
    double yval = x[y_var->getIndex()];

    // The tangent at xval is valid only if the whole node domain lies on
    // xval's side of the pole.
    if (xval > 0.0 ? x_var->getLb() < 0.0 : x_var->getUb() > 0.0) {
      continue;
    }
    if (addCut_(*cd, xval, yval, rel, r_mods)) {
      *status = SepaResolve;
      ++sStats_.tangentcuts;
    }
  }
}

void RecipHandler::getBranchingCandidates(RelaxationPtr, const DoubleVector &x,
                                          ModVector &, BrVarCandSet &cands,
                                          BrCandVector &, bool &is_inf)
{
  std::map<ConstVariablePtr, double> allCands;
  std::map<ConstVariablePtr, double>::iterator curc_it;

  is_inf = false;
  for (RecipConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    double curviol = getViol_(**it, x);
    if (curviol > eTol_) {
      ConstVariablePtr v = (*it)->riv;
      if (!std::isfinite(getBrPoint_(v, x[v->getIndex()]))) {
        v = (*it)->rov;
        if (!std::isfinite(getBrPoint_(v, x[v->getIndex()]))) continue;
      }
      curc_it = allCands.find(v);
      if (curc_it == allCands.end()) {
        allCands[v] = curviol;
      } else {
        curc_it->second += curviol;
      }
    }
  }

  for (curc_it = allCands.begin(); curc_it != allCands.end(); ++curc_it) {
    BrVarCandPtr br_can = (BrVarCandPtr) new BrVarCand(
        curc_it->first, curc_it->first->getIndex(), curc_it->second,
        curc_it->second);
    cands.insert(br_can);
  }
}

// NaN indicates that no finite double is strictly inside the interval.
double RecipHandler::getBrPoint_(VariablePtr v, double xval) const
{
  const double lb = v->getLb(), ub = v->getUb();
  if (!(lb < ub)) return NAN;
  if (lb < 0.0 && ub > 0.0) return 0.0;
  const double first = std::nextafter(lb, ub);
  const double last = std::nextafter(ub, lb);
  if (first > last || !std::isfinite(first) || !std::isfinite(last)) return NAN;
  double split;
  if (std::isfinite(lb) && std::isfinite(ub)) {
    const double width = ub - lb; // one sign: finite
    split = std::isfinite(xval) ? std::min(std::max(xval, lb + 0.1 * width),
                                           ub - 0.1 * width)
                                : lb + 0.5 * width;
  } else if (std::isfinite(xval) && xval >= first && xval <= last) {
    split = xval;
  } else {
    const double end = std::isfinite(lb) ? lb : ub;
    const double mx = std::numeric_limits<double>::max();
    const double step = std::max(1.0, std::fabs(end));
    split = step >= mx - std::fabs(end) ? std::copysign(mx, end)
             : (std::isfinite(lb) ? end + step : end - step);
  }
  return std::min(std::max(split, first), last);
}


ModificationPtr RecipHandler::getBrMod(BrCandPtr cand, DoubleVector &x,
                                       RelaxationPtr, BranchDirection brdir)
{
  BrVarCandPtr vcand = dynamic_cast<BrVarCand *>(cand);
  VariablePtr v = vcand->getVar();
  double value = getBrPoint_(v, x[v->getIndex()]);

  if (!std::isfinite(value)) {
    throw std::logic_error("RecipHandler: stale branching candidate has no interior split");
  }
  LinModsPtr lmods = new LinMods();
  VarBoundModPtr bmod = (VarBoundModPtr) new VarBoundMod(
      v, (brdir == DownBranch) ? Upper : Lower, value);
  lmods->insert(bmod);
  return lmods;
}

Branches RecipHandler::getBranches(BrCandPtr cand, DoubleVector &x,
                                   RelaxationPtr rel, SolutionPoolPtr)
{
  BrVarCandPtr vcand = dynamic_cast<BrVarCand *>(cand);
  VariablePtr v = vcand->getVar();   // relaxation variable
  VariablePtr v2 = 0;                // original variable
  double value = getBrPoint_(v, x[v->getIndex()]);
  if (!std::isfinite(value)) {
    throw std::logic_error("RecipHandler: stale branching candidate has no interior split");
  }
  VarBoundModPtr mod;
  Branches branches = (Branches) new BranchPtrVector();

  // Down branch
  BranchPtr branch = (BranchPtr) new Branch();
  if (modProb_) {
    v2 = rel->getOriginalVar(v);
    mod = (VarBoundModPtr) new VarBoundMod(v2, Upper, value);
    branch->addPMod(mod);
  }
  if (modRel_) {
    mod = (VarBoundModPtr) new VarBoundMod(v, Upper, value);
    branch->addRMod(mod);
  }
  branch->setActivity(value);
  branches->push_back(branch);

  // Up branch
  branch = (BranchPtr) new Branch();
  if (modProb_) {
    mod = (VarBoundModPtr) new VarBoundMod(v2, Lower, value);
    branch->addPMod(mod);
  }
  if (modRel_) {
    mod = (VarBoundModPtr) new VarBoundMod(v, Lower, value);
    branch->addRMod(mod);
  }
  branch->setActivity(value);
  branches->push_back(branch);

  vcand->setNumBranches(2);
#if SPEW
  log_->msgStream(LogDebug1) << me_ << "branching on " << v->getName()
                             << " <= " << value << " or >= " << value
                             << std::endl;
#endif
  return branches;
}

bool RecipHandler::propRecipBnds_(RecipConsPtr cd, bool *changed,
                                 RelaxationPtr rel, ModVector *pm, ModVector *rm)
{
  VariablePtr x = cd->iv, y = cd->ov;
  VariablePtr rx = rel ? rel->getRelaxationVar(x) : x;
  VariablePtr ry = rel ? rel->getRelaxationVar(y) : y;
  double xl = rx->getLb(), xu = rx->getUb();
  double yl = ry->getLb(), yu = ry->getUb();
  if (rel && modProb_) {
    xl = std::max(xl, x->getLb());
    xu = std::min(xu, x->getUb());
    yl = std::max(yl, y->getLb());
    yu = std::min(yu, y->getUb());
  }

  if (xl > xu || xl == INFINITY || xu == -INFINITY ||
      yl > yu || yl == INFINITY || yu == -INFINITY) return true;

  // Hull of the images over the positive and the negative branch.
  double nxl = INFINITY, nxu = -INFINITY, nyl = INFINITY, nyu = -INFINITY;
  for (int sign : {1, -1}) {
    double al = sign > 0 ? xl : -xu, au = sign > 0 ? xu : -xl;   // x as |x|
    double bl = sign > 0 ? yl : -yu, bu = sign > 0 ? yu : -yl;   // y as |y|
    double rl, ru;
    if (x == y) {
      al = std::max(al, 1.0);
      au = std::min(au, 1.0);
      bl = std::max(bl, 1.0);
      bu = std::min(bu, 1.0);
    }
    al = std::max(al, isInt_(x) ? 1.0 : 0.0);
    bl = std::max(bl, isInt_(y) ? 1.0 : 0.0);
    if (al > au || bl > bu || au <= 0.0 || bu <= 0.0) continue;
    recipBnds_(al, au, rl, ru);
    bl = std::max(bl, rl);
    bu = std::min(bu, ru);
    roundIntBnds_(y, bl, bu);
    if (bl > bu || bu <= 0.0) continue;
    recipBnds_(bl, bu, rl, ru);
    al = std::max(al, rl);
    au = std::min(au, ru);
    roundIntBnds_(x, al, au);
    if (al > au) continue;
    if (sign < 0) {
      const double sa = al, sb = bl;
      al = -au; au = -sa;
      bl = -bu; bu = -sb;
    }
    nxl = std::min(nxl, al);
    nxu = std::max(nxu, au);
    nyl = std::min(nyl, bl);
    nyu = std::max(nyu, bu);
  }
  if (x == y) {
    nxl = nyl = std::max(nxl, nyl);
    nxu = nyu = std::min(nxu, nyu);
  }
  if (nxl > nxu) return true;

  if (!rel) {
    if (x->getLb() < nxl || x->getUb() > nxu) {
      x->setLb_(nxl);
      x->setUb_(nxu);
      ++pStats_.vBnd;
      *changed = true;
    }
    if (y->getLb() < nyl || y->getUb() > nyu) {
      y->setLb_(nyl);
      y->setUb_(nyu);
      ++pStats_.vBnd;
      *changed = true;
    }
  } else {
    if (modProb_) {
      applyNodeBnds_(x, p_, nxl, nxu, *pm, changed);
      applyNodeBnds_(y, p_, nyl, nyu, *pm, changed);
    }
    if (modRel_) {
      applyNodeBnds_(rx, rel, nxl, nxu, *rm, changed);
      applyNodeBnds_(ry, rel, nyl, nyu, *rm, changed);
    }
  }
  return false;
}

bool RecipHandler::varBndsFromCons_(bool *changed)
{
  for (RecipConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    if (propRecipBnds_(*it, changed)) {
      return true;
    }
  }
  return false;
}

SolveStatus RecipHandler::presolve(PreModQ *, bool *changed, Solution **)
{
  ++pStats_.iters;
  *changed = false;
  if (varBndsFromCons_(changed)) {
    return SolvedInfeasible;
  }
  return Finished;
}

bool RecipHandler::presolveNode(RelaxationPtr rel, NodePtr, SolutionPoolPtr,
                                ModVector &p_mods, ModVector &r_mods)
{
  for (unsigned pass = 0; pass < 32; ++pass) {
    bool changed = false;
    for (RecipConsPtr cd : consd_) {
      if (propRecipBnds_(cd, &changed, rel, &p_mods, &r_mods)) return true;
    }
    if (!changed) break;
  }
  if (modRel_) {
    for (RecipConsPtr cd : consd_) {
      if (relaxRecip_(*cd, rel, false, &r_mods)) return true;
    }
  }
  return false;
}

std::string RecipHandler::getName() const
{
  return "RecipHandler (Handling 1/x terms).";
}

void RecipHandler::writeStats(std::ostream &out) const
{
  std::streamsize p = out.precision(6);
  out << me_ << "Presolve: iterations           = " << pStats_.iters << std::endl
      << me_ << "Presolve: bounds tightened     = " << pStats_.vBnd << std::endl
      << me_ << "Number of 1/x constraints      = " << consd_.size() << std::endl
      << me_ << "Time in relaxation             = " << relTime_ << std::endl
      << me_ << "Calls to separate              = " << sStats_.iters << std::endl
      << me_ << "Tangent cuts added             = " << sStats_.tangentcuts
      << std::endl;
  out.precision(p);
}
