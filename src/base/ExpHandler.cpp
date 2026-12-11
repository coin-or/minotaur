//
//     Minotaur -- It's only 1/2 bull
//
//     (C)opyright 2010 - 2025 The Minotaur Team.
//

/**
 * \file ExpHandler.cpp
 * \brief Implement the handler for functions of type
 * y=e^x.
 * \author Neeraj Kumar, IIT Bombay
 */


#include <cmath>
#include <algorithm>
#include "LinConMod.h"
#include <iostream>
#include "MinotaurConfig.h"
#include "Branch.h"
#include "BrVarCand.h"
#include "Constraint.h"
#include "Environment.h"
#include "ExpHandler.h"
#include "Function.h"
#include "LinMods.h"
#include "Logger.h"
#include "Node.h"
#include "QuadraticFunction.h"
#include "Relaxation.h"
#include "SolutionPool.h"
#include "Variable.h"

using namespace Minotaur;

const std::string ExpHandler::me_ = "ExpHandler: ";
ExpHandler::ExpHandler(EnvPtr env, ProblemPtr problem)
  : bStats_(),
    pStats_(),
    sStats_(),
    LBd_(-1e6),
    UBd_(700),
    bTol_(1e-6),
    env_(env),
    orig_(problem),
    optCuts_(),
    aTol_(1e-6),
    rTol_(1e-6),
    eTol_(1e-8),
    vTol_(1e-6),
    p_(problem),
    log_(env->getLogger()),
    timer_(0),
    relTime_(0.0),
    tmpX_(),
    grad_()
{
  setModFlags(true, true);
  tmpX_.assign(problem->getNumVars(), 0.0);
  grad_.assign(problem->getNumVars(), 0.0);
}
ExpHandler::~ExpHandler()
{
  for (ExpConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    delete *it;
  }
}

// replaces initRelax_ and updateRelax_
ModificationPtr ExpHandler::relaxExp_(ExpCons &cd, RelaxationPtr rel, bool init)
{
  if (init) {
    cd.riv = rel->getRelaxationVar(cd.iv);
    cd.rov = rel->getRelaxationVar(cd.ov);
    cd.secCon = 0;
    cd.linCons.clear();
    cd.lastCutX = NAN;
  }
  ModificationPtr mod = cd.sense == 'G' ? 0 : addSecant_(cd, rel);
  if (init && cd.sense != 'L') {
    addLin_(cd, rel);                // tangents once at root; more via separate()
  }
  return mod;
}

void ExpHandler::relaxInitInc(RelaxationPtr rel, SolutionPool *, bool *is_inf)
{
  for (ExpConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    relaxExp_(**it, rel, true);
  }
  *is_inf = false;
}

void ExpHandler::relaxNodeInc(NodePtr node, RelaxationPtr rel, bool *is_infeasible)
{
  for (ExpConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    if (modRel_) {
      ModificationPtr mod = relaxExp_(**it, rel, false);
      if (mod) {
        node->addRMod(mod);
      }
    }
  }
  *is_infeasible = false;
}



ModificationPtr ExpHandler::addSecant_(ExpCons &cd, RelaxationPtr rel)
{
  const double l = cd.riv->getLb();
  const double u = cd.riv->getUb();
  LinearFunctionPtr lf = new LinearFunction();
  lf->addTerm(cd.rov, 1.0);
  double rhs = INFINITY;
  if (std::isfinite(u)) {
    const long double eu = std::exp(static_cast<long double>(u));
    long double intercept = eu;
    if (std::isfinite(l) && l < u && std::isfinite(eu)) {
      const long double el = std::exp(static_cast<long double>(l));
      const double m = (eu - el) / (static_cast<long double>(u) - l);
      if (std::isfinite(m)) {
        lf->addTerm(cd.riv, -m);
        // LinearFunction may drop a small slope. Use the stored coefficient.
        const long double k = lf->getWeight(cd.riv);
        intercept = std::max(std::fma(k, l, el), std::fma(k, u, eu));
      }
    }
    rhs = std::nextafter(static_cast<double>(intercept), INFINITY);
  }

  if (!cd.secCon) {
    cd.secCon = rel->newConstraint(new Function(lf), -INFINITY, rhs);
  } else if (cd.secCon->getUb() == rhs &&
             cd.secCon->getLinearFunction()->getWeight(cd.riv) ==
             lf->getWeight(cd.riv)) {
    delete lf;
  } else {
    LinConModPtr mod = new LinConMod(cd.secCon, lf, -INFINITY, rhs);
    mod->applyToProblem(rel);
    return mod;
  }
  return 0;
}

ConstraintPtr ExpHandler::addTangent_(VariablePtr x, VariablePtr y, double x0,
                                      RelaxationPtr rel)
{
  double d = std::exp(x0);
  LinearFunctionPtr lf = (LinearFunctionPtr) new LinearFunction();
  lf->addTerm(y, 1.0);
  lf->addTerm(x, -d);
  const double rhs = d * (1.0 - x0);
  if (!std::isfinite(rhs) || lf->getWeight(x) != -d || d == 0.0) {
    delete lf;
    return 0;
  }
  return rel->newConstraint(new Function(lf), rhs, INFINITY);
}


void ExpHandler::addLin_(ExpCons &cd, RelaxationPtr rel)
{
  double a = std::max(cd.riv->getLb(), LBd_);
  double b = std::min(cd.riv->getUb(), UBd_);
  double pts[3] = {a, b, 0.5 * (a + b)};
  int n = 1;                         // fixed variable: one tangent is enough

  if (b - a > 1e-5) {
    // third point: intersection of tangents at a and b, kept 5% inside
    double d   = b - a;
    double xi  = b - 1.0 + d / std::expm1(d);
    double pad = 0.05 * d;
    pts[2] = std::min(std::max(xi, a + pad), b - pad);
    n = 3;
  }
  for (int i = 0; i < n; ++i) {
    ConstraintPtr tangent = addTangent_(cd.riv, cd.rov, pts[i], rel);
    if (tangent) {
      cd.linCons.push_back(tangent);
    }
  }
}

double ExpHandler::getViol_(const ExpCons &cd, const DoubleVector &x) const
{
  double xval = x[cd.riv->getIndex()];
  double fhat = x[cd.rov->getIndex()];

  const double fval = std::exp(xval);
  if (!std::isfinite(fval)) {
    return cd.sense == 'L' && std::isfinite(fhat) ? 0.0 : INFINITY;
  }
  double gap = fhat - fval;
  if (cd.sense == 'G') {
    gap = std::min(0.0, gap);
  } else if (cd.sense == 'L') {
    gap = std::max(0.0, gap);
  }
  const double absViol = std::fabs(gap);
  double relViol = absViol;
  if (std::fabs(fval) + absViol > 1.0) {
    relViol = absViol / (std::fabs(fval) + absViol);
  }
  return relViol;
}


void ExpHandler::addConstraint(ConstraintPtr newcon,
                               ConstVariablePtr ivar,
                               ConstVariablePtr ovar,
                               char sense)
{
  Handler::addConstraint(newcon);

  // Drop constness internally to allow bound changes in presolve
  VariablePtr vivar = (VariablePtr) ivar;
  VariablePtr vovar = (VariablePtr) ovar;

  consd_.push_back(new ExpCons(newcon, vivar, vovar, sense));
}


void ExpHandler::addCut_(ExpCons &cd, VariablePtr x, VariablePtr y,
                         double xval, double yval, RelaxationPtr rel,
                         bool &ifcuts)
{
  // Cut only if the LP can see it (gap above LP tolerance, scaled by |y|)
  // and it is not the same point as last time. Otherwise the node re-solves
  // an unchanged LP forever; report "no cut" so the node branches instead.
  double ey  = std::exp(xval);
  double gap = ey - yval;
  ifcuts = (gap > aTol_ * std::max(1.0, std::fabs(ey))) &&
           !(std::fabs(xval - cd.lastCutX) < 1e-9);
  if (ifcuts) {
    ifcuts = addTangent_(x, y, xval, rel) != 0;
    if (ifcuts) {
      cd.lastCutX = xval;
    }
  }
}

bool ExpHandler::isFeasible(ConstSolutionPtr sol, RelaxationPtr rel,
                            bool &should_prune, double &inf_meas)
{
  return isFeasible_(sol, rel, should_prune, inf_meas);
}


bool ExpHandler::isFeasible_(ConstSolutionPtr sol, RelaxationPtr, bool &,
                             double &inf_meas)
{
  const double *primal = sol->getPrimal();
  DoubleVector x(primal, primal + p_->getNumVars());
  bool isfeas = true;
  inf_meas = 0.0;

  for (ExpConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    double viol = getViol_(**it, x);
    if (viol > eTol_) {
      isfeas = false;
      inf_meas += viol;
#if SPEW
      log_->msgStream(LogDebug1) << me_ << "Exp constraint violated: ";
      (*it)->con->write(log_->msgStream(LogDebug1));
      log_->msgStream(LogDebug1) << " | Violation = " << viol << std::endl;
#endif
    }
  }
  return isfeas;
}


void ExpHandler::separate(ConstSolutionPtr sol, NodePtr node, RelaxationPtr rel,
                          CutManager* cutman, SolutionPoolPtr s_pool,
                          ModVector& p_mods, ModVector& r_mods, bool* sol_found,
                          SeparationStatus* status)
{
  (void)node; (void)cutman; (void)s_pool; (void)p_mods; (void)r_mods;
  
  double xval, yval;
  const double* x = sol->getPrimal();
  bool ifcuts = false;
  ++sStats_.iters;
  *sol_found = false;
  
  for(ExpConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    ExpCons* cd = *it;
    
    // Get current relaxation variables
    VariablePtr x_var = rel->getRelaxationVar(cd->iv);
    VariablePtr y_var = rel->getRelaxationVar(cd->ov);
    
    xval = x[x_var->getIndex()];
    yval = x[y_var->getIndex()];

    if (cd->sense == 'L' || xval > UBd_) continue;

    bool added = false;
    addCut_(*cd, x_var, y_var, xval, yval, rel, added);

#if SPEW
    if (added) {
      log_->msgStream(LogDebug1) << me_ << "tangent added at x = " << xval
                                 << " e^x = " << exp(xval) << " y = " << yval
                                 << " gap = " << exp(xval) - yval << std::endl;
    }
#endif

       if (added) {
      ifcuts = true;
       ++sStats_.tangentcuts;
    }
  }

  if (ifcuts) {
    *status = SepaResolve;
  }
}
void ExpHandler::getBranchingCandidates(RelaxationPtr,
                                        const DoubleVector &x,
                                        ModVector &,
                                        BrVarCandSet &cands,
                                        BrCandVector &,
                                        bool &is_inf)
{
  is_inf = false;
  std::map<ConstVariablePtr, double> allCands;
  std::map<ConstVariablePtr, double>::iterator curc_it;

  for (ExpConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    ExpCons &cd = **it;
    double curviol = getViol_(cd, x);
    if (curviol > eTol_) {


#if SPEW
      log_->msgStream(LogDebug1) 
          << "branching candidate for e^x: " << cd.iv->getName()
          << " value = " << x[cd.riv->getIndex()] 
          << " aux var: " << cd.ov->getName()
          << " value = " << x[cd.rov->getIndex()] 
          << " violation = " << curviol << std::endl;
#endif

      ConstVariablePtr v = cd.riv;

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
      curc_it->first,
      curc_it->first->getIndex(),
      curc_it->second,
      curc_it->second);
    cands.insert(br_can);
  }
}

ModificationPtr ExpHandler::getBrMod(BrCandPtr cand,
                                     DoubleVector &x,
                                     RelaxationPtr,
                                     BranchDirection brdir)
{
  LinModsPtr lmods = (LinModsPtr) new LinMods();

  double minFromBds = 0.1;
  BrVarCandPtr vcand = dynamic_cast<BrVarCand *>(cand);
  VariablePtr v = vcand->getVar();

  double xval = x[v->getIndex()];
  double value = xval;
double lb  = std::max(v->getLb(), LBd_);
double ub  = std::min(v->getUb(), UBd_);
double len = ub - lb;
    if (value < lb + minFromBds * len) {
  value = lb + minFromBds * len;
} else if (value > ub - minFromBds * len) {
  value = ub - minFromBds * len;
}
  if (!(value > v->getLb() + 1e-8 && value < v->getUb() - 1e-8)) {
    log_->msgStream(LogDebug1) <<me_<< "Warning!  Branching on variable with bounds/value: ["
              << v->getLb() << " , " << value << "  " << v->getUb() << " ]"
              << std::endl;
  }

  if (brdir == DownBranch) {
    VarBoundModPtr bmod = (VarBoundModPtr) new VarBoundMod(v, Upper, value);
    lmods->insert(bmod);
    //add linearization correspoding to new bound
  } else if (brdir == UpBranch) {
    VarBoundModPtr bmod = (VarBoundModPtr) new VarBoundMod(v, Lower, value);
    lmods->insert(bmod);
    //add linearization correspoding to new bound
  }

  return lmods;
}

Branches ExpHandler::getBranches(BrCandPtr cand,
                                 DoubleVector &x,
                                 RelaxationPtr rel,
                                 SolutionPoolPtr)
{
 double minFromBds = 0.1;
  BrVarCandPtr vcand = dynamic_cast<BrVarCand *>(cand);
  VariablePtr v = vcand->getVar(); // Relaxation variable
  VariablePtr v2 = 0;              // Original variable
  double xval = x[v->getIndex()];
  double value = xval;
 double lb  = std::max(v->getLb(), LBd_);
double ub  = std::min(v->getUb(), UBd_);
double len = ub - lb;  VarBoundModPtr mod;
  Branches branches = (Branches) new BranchPtrVector();
if (value < lb + minFromBds * len) {
  value = lb + minFromBds * len;
} else if (value > ub - minFromBds * len) {
  value = ub - minFromBds * len;
}
  if (!(value > v->getLb() + 1e-8 && value < v->getUb() - 1e-8)) {
    log_->msgStream(LogDebug1) << "Warning!  Branching on variable with bounds/value: ["
              << v->getLb() << " , " << value << "  " << v->getUb() << " ]"
              << std::endl;
  }

 
    // Down Branch
 
  BranchPtr branch = (BranchPtr) new Branch();
 
  // Problem Modification 
  if (modProb_) {
    v2 = rel->getOriginalVar(v);
    mod = (VarBoundModPtr) new VarBoundMod(v2, Upper, value);
    branch->addPMod(mod);
  }
  
  if(modRel_) 
  {
    mod = (VarBoundModPtr) new VarBoundMod(v, Upper, value);
    branch->addRMod(mod);
  }
  
  branch->setActivity(value);
  branches->push_back(branch);

    // Up Branch
   branch = (BranchPtr) new Branch();
  
  // Problem Modification
  if (modProb_) {
    mod = (VarBoundModPtr) new VarBoundMod(v2, Lower, value);
    branch->addPMod(mod);
  }
  
  if(modRel_)
  {
    mod = (VarBoundModPtr) new VarBoundMod(v, Lower, value);
    branch->addRMod(mod);
  }
  
  branch->setActivity(value);
  branches->push_back(branch);
  vcand->setNumBranches(2);
 #if SPEW
  log_->msgStream(LogDebug1)
      << me_ << "branching on " << v->getName() << " <= " << value << " or "
      << " >= " << value << std::endl;
#endif

  return branches;
}





double ExpHandler::addDefaultExpBounds_(VariablePtr x, BoundType lu)
{
  if (lu == Lower) {
    if (x->getLb() > -INFINITY) return x->getLb();     // given: keep
    ++bStats_.dlb;
    return std::min(LBd_, x->getUb());
  }
  if (x->getUb() < INFINITY) return x->getUb();
  ++bStats_.dub;
  return std::max(UBd_, x->getLb());
}



bool ExpHandler::expBounds_(char sense, VariablePtr ov,
                            double &xl, double &xu, double &yl, double &yu)
{
  if (sense == 'E' || sense == 'G') {
    if (yu <= 0.0) {
      return true;
    }
    double l = std::max(0.0, std::nextafter(std::exp(xl), -INFINITY));
    const VariableType t = ov->getType();
    if (t == Integer || t == ImplInt || t == Binary || t == ImplBin) {
      l = std::max(1.0, l);
    }
    yl = std::max(yl, l);
    xu = std::min(xu, std::nextafter(std::log(yu), INFINITY));
  }
  if (sense == 'E' || sense == 'L') {
    yu = std::min(yu, std::nextafter(std::exp(xu), INFINITY));
    if (yl > 0.0) {
      xl = std::max(xl, std::nextafter(std::log(yl), -INFINITY));
    }
  }
  return xl > xu + eTol_ || yl > yu + eTol_;
}

void ExpHandler::roundIntBnds_(VariablePtr v, double &lb, double &ub)
{
  const VariableType t = v->getType();
  if (t == Binary || t == ImplBin || t == Integer || t == ImplInt) {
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

void ExpHandler::applyNodeBnds_(VariablePtr v, ProblemPtr p, double lb,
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

bool ExpHandler::propExpBnds_(ExpConsPtr cd, bool *changed)
{
  double xl = cd->iv->getLb(), xu = cd->iv->getUb();
  double yl = cd->ov->getLb(), yu = cd->ov->getUb();
  if (expBounds_(cd->sense, cd->ov, xl, xu, yl, yu) ||
      updatePBnds_(cd->iv, xl, xu, changed) < 0 ||
      updatePBnds_(cd->ov, yl, yu, changed) < 0) {
    return true;
  }
  return updatePBnds_(cd->iv, addDefaultExpBounds_(cd->iv, Lower),
                      addDefaultExpBounds_(cd->iv, Upper), changed) < 0;
}

int ExpHandler::updatePBnds_(VariablePtr v, double lb, double ub, bool *changed)
{
  roundIntBnds_(v, lb, ub);
  lb = std::max(lb, v->getLb());
  ub = std::min(ub, v->getUb());
  if (lb > ub) {
    return lb > ub + eTol_ ? -1 : 0;
  }
  if (lb > v->getLb() || ub < v->getUb()) {
    v->setLb_(lb);
    v->setUb_(ub);
    *changed = true;
    ++pStats_.vBnd;
  }
  return 0;
}

int ExpHandler::tightenNode_(VariablePtr v, double lb, double ub,
                             RelaxationPtr rel, bool *changed,
                             ModVector &p_mods, ModVector &r_mods)
{
  VariablePtr rv = rel->getRelaxationVar(v);
  roundIntBnds_(v, lb, ub);
  lb = std::max(lb, rv->getLb());
  ub = std::min(ub, rv->getUb());
  if (modProb_) {
    lb = std::max(lb, v->getLb());
    ub = std::min(ub, v->getUb());
  }
  if (lb > ub) {
    return lb > ub + eTol_ ? -1 : 0;
  }
  if (modProb_) {
    applyNodeBnds_(v, p_, lb, ub, p_mods, changed);
  }
  if (modRel_) {
    applyNodeBnds_(rv, rel, lb, ub, r_mods, changed);
  }
  return 0;
}

bool ExpHandler::varBndsFromCons_(bool *changed)
{
  bool is_inf = false;

  for (std::vector<ExpConsPtr>::const_iterator it = consd_.begin();
       it != consd_.end(); ++it) {
    is_inf = propExpBnds_(*it, changed);
    if (is_inf) {
      return true;
    }
  }

  return false;
}

SolveStatus ExpHandler::presolve(PreModQ *,
                                 bool *changed,
                                 Solution **)
{
  bool is_inf = false;
  SolveStatus status = Started;
  ++pStats_.iters;
  *changed = false;

  if (!consd_.empty()) {
    is_inf = varBndsFromCons_(changed);
    if (is_inf) {
      status = SolvedInfeasible;
      return status;
    }
  }

    if (status == Started) {
    status = Finished;
  }

  return status;
}

bool ExpHandler::presolveNode(RelaxationPtr rel, NodePtr, SolutionPoolPtr,
                              ModVector &p_mods, ModVector &r_mods)
{
  bool changed;
  do {
    changed = false;
    for (ExpConsPtr cd : consd_) {
      VariablePtr rx = rel->getRelaxationVar(cd->iv);
      VariablePtr ry = rel->getRelaxationVar(cd->ov);
      double xl = rx->getLb(), xu = rx->getUb();
      double yl = ry->getLb(), yu = ry->getUb();
      if (modProb_) {
        xl = std::max(xl, cd->iv->getLb());
        xu = std::min(xu, cd->iv->getUb());
        yl = std::max(yl, cd->ov->getLb());
        yu = std::min(yu, cd->ov->getUb());
      }
      if (expBounds_(cd->sense, cd->ov, xl, xu, yl, yu) ||
          tightenNode_(cd->iv, xl, xu, rel, &changed, p_mods, r_mods) < 0 ||
          tightenNode_(cd->ov, yl, yu, rel, &changed, p_mods, r_mods) < 0) {
        return true;
      }
    }
  } while (changed);

  if (modRel_) {
    for (ExpConsPtr cd : consd_) {
      if ((cd->sense == 'E' || cd->sense == 'L') && cd->secCon) {
        ModificationPtr mod = addSecant_(*cd, rel);
        if (mod) {
          r_mods.push_back(mod);
        }
      }
    }
  }
  return false;
}

std::string ExpHandler::getName() const
{
  return "ExpHandler (Handling e^x terms).";
}

void ExpHandler::writeStats(std::ostream &out) const
{   
  std::streamsize p = out.precision(6);

  out << me_ << "Statistics for presolve by ExpHandler:" << std::endl
      << me_ << "Number of iterations            = " << pStats_.iters << std::endl
      << me_ << "Number of exp constraints       = " << consd_.size() << std::endl
      << me_ << "Times variables tightened       = " << pStats_.vBnd << std::endl
      << me_ << "Time taken in presolve          = " << pStats_.time << std::endl;

  out << me_ << "Statistics for relaxation by ExpHandler:" << std::endl
      << me_ << "Time taken in relaxation        = " << relTime_ << std::endl
      << me_ << "Constraints with default lb     = " << bStats_.dlb << std::endl
      << me_ << "Constraints with default ub     = " << bStats_.dub << std::endl;

  out << me_ << "Statistics for separation by ExpHandler:" << std::endl
      << me_ << "Number of calls to separate     = " << sStats_.iters << std::endl
      << me_ << "Number of tangent cuts added    = " << sStats_.tangentcuts << std::endl
      << me_ << "Time taken in separation        = " << sStats_.time << std::endl;
  out.precision(p);
}
