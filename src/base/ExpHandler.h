//
//     Minotaur -- It's only 1/2 bull
//
//     (C)opyright 2010 - 2025 The Minotaur Team.
//

/**
 * \file ExpHandler.h
 * \brief Implement the handler for functions of type
 * y=e^x
 * \author Neeraj Kumar, IIT Bombay
 */

//y=e^x and exp constraints have same meaning
#ifndef MINOTAUREXPHANDLER_H
#define MINOTAUREXPHANDLER_H

#include "Handler.h"
#include "Types.h"
#include <cmath>
#include "Timer.h"
namespace Minotaur {

  class Engine;
  class Function;
  class LinearFunction;
  class Objective;
  class Problem;
  typedef LinearFunction *LinearFunctionPtr;
  typedef Objective *ObjectivePtr;


  class ExpHandler : public Handler {

  public:
    // Constructor
    ExpHandler(EnvPtr env, ProblemPtr problem);
    // Destructor
    ~ExpHandler();

    /**
     * \Register an exponential constraint with the handler.
     * \ ivar: input variable x
     * \ ovar: output variable y
     * \ sense: 'L', 'G', or 'E'
     */
    void addConstraint(ConstraintPtr newcon, ConstVariablePtr ivar,
                       ConstVariablePtr ovar, char sense = 'E');

    // base class method—not used here
    void addConstraint(ConstraintPtr) override { assert(0); }

   
    // Full relaxation (unused)
    void relaxInitFull(RelaxationPtr, SolutionPool *, bool *) override {}

    // Create initial relaxation at root and then updation
    void relaxInitInc(RelaxationPtr rel, SolutionPool *, bool *is_inf) override;

    //Base Class method
    bool isFeasible(ConstSolutionPtr sol, RelaxationPtr relaxation,
                    bool &should_prune, double &inf_meas) override;

    // Separation (cuts) — not implemented yet.
    void separate(ConstSolutionPtr sol, NodePtr node, RelaxationPtr rel,
                  CutManager *cutman, SolutionPoolPtr s_pool,
                  ModVector &p_mods, ModVector &r_mods, bool *sol_found,
                  SeparationStatus *status)override;

    // Full relaxation at a node (unused for ExpHandler)
    void relaxNodeFull(NodePtr, RelaxationPtr, bool *)override {}

    // Incremental relaxation at a node.
    void relaxNodeInc(NodePtr node, RelaxationPtr rel, bool *isInfeasible) override;

    // Branching candidates.
    void getBranchingCandidates(RelaxationPtr rel, const DoubleVector &x,
                                ModVector &mods, BrVarCandSet &cands,
                                BrCandVector &gencands, bool &is_inf) override;

    // Branch modification for a variable.
    ModificationPtr getBrMod(BrCandPtr cand, DoubleVector &x,
                             RelaxationPtr rel, BranchDirection dir) override;

    // Generate branches.
    Branches getBranches(BrCandPtr cand, DoubleVector &x, RelaxationPtr rel,
                         SolutionPoolPtr s_pool) override;

    // Top-level presolve.
    SolveStatus presolve(PreModQ *pre_mods, bool *changed, Solution **sol) override;

    // Node-level presolve.
    bool presolveNode(RelaxationPtr p, NodePtr node, SolutionPoolPtr s_pool,
                      ModVector &p_mods, ModVector &r_mods) override;

    // Name of the handler.
    std::string getName() const override;

    // Stats
    void writeStats(std::ostream &out) const override;
  



  private:
    // Per-constraint data for exponential constraints
    struct ExpCons
    {
      ConstraintPtr con;         ///< Original constraint
      ConstVariablePtr iv;       ///< Input variable x
      ConstVariablePtr ov;       ///< Output variable y
      VariablePtr riv;           ///< Relaxation var for x
      VariablePtr rov;           ///< Relaxation var for y
      char sense;                ///< 'L','G','E'
      ConstraintPtr secCon;      ///< Secant constraint
      ConstraintVector linCons;  ///< Linearization constraints
      double lastCutX;         ///< x of the last separation tangent

      ExpCons(ConstraintPtr newcon, ConstVariablePtr ivar,
              ConstVariablePtr ovar, char s)
        : con(newcon),
          iv(ivar),
          ov(ovar),
          riv(0),
          rov(0),
          sense(s),
          secCon(0),
          linCons(),
          lastCutX(NAN)
      {
      }
    };

    typedef ExpCons *ExpConsPtr;
    typedef std::vector<ExpConsPtr> ExpConsVec;
    typedef ExpConsVec::iterator ExpConsIter;

    // All exp constraints data
    ExpConsVec consd_;

    // For printing
    static const std::string me_;

    //Stats to store separation data
 struct SepaStats {
    int iters;       ///> Number of times separate called.
    int tangentcuts; ///> Number of total cuts added.
    int optcuts;     ///> Number of optional cuts added.
    int optrem;      ///> Number of optional cuts removed.
    double time;     ///> Total time used in separation
  };

    struct ExpPresolveStats
    {
      UInt iters;
      double time;
      UInt conDel;
      UInt vBnd;
      UInt nMods;

      ExpPresolveStats()
        : iters(0),
          time(0.0),
          conDel(0),
          vBnd(0),
          nMods(0)
      {
      }
    };

    struct BoundTighteningStats
    {
      int niters;
      int nLP;
      int dlb;
      int dub;
      double timeLP;
    };

    BoundTighteningStats bStats_;
    ExpPresolveStats pStats_;
    SepaStats sStats_;
    // Default bounds for presolve
    double LBd_;
    double UBd_;

    double bTol_;  ///< minimum tightening threshold

    // Environment
    EnvPtr env_;

    //Problem pointer to the original problem
    ProblemPtr orig_;

 // Optional cuts
    ConstraintVector optCuts_;


    // Absolute feasibility tolerance
    double aTol_;

    // Relative feasibility tolerance
    double rTol_;

    // Tolerances for exp constraints
    double eTol_;

    // Tolerance for when lower and upper bounds are considered equal
    double vTol_;
    // Problem pointer to the transformed problem
    ProblemPtr p_;

        // Expger
    LoggerPtr log_;
    const Timer *timer_;   ///< shared timer from Environment
    double relTime_;       ///< time in relaxInitInc + relaxNodeInc
    // Temporary vectors for evaluations
    DoubleVector tmpX_;
    DoubleVector grad_;

    
    //separating 
    void addCut_(ExpCons &cd, VariablePtr x, VariablePtr y, double xval,
                 double yval, RelaxationPtr rel, bool &ifcuts); 


    //add default bounds for x in y=e^x if no finite bound was added by presolve
    double addDefaultExpBounds_(VariablePtr x, BoundType lu);

    /**
     * \Add or update linearization cuts for y = e^x around sample points.
     * \Used for convex underestimators of e^x 
     */
    void addLin_(ExpCons &cd, RelaxationPtr rel);


    /**
    * \Add or update the secant inequality for y = e^x
    * \Used in both initRelaxFor() and updateRelaxFor()
    */
    ModificationPtr addSecant_(ExpCons &cd, RelaxationPtr rel);


/**
    * \Add or update the tangent inequality for y = e^x
    * \Used in both initRelaxFor() and separation
    */
    ConstraintPtr addTangent_(VariablePtr x, VariablePtr y, double x0,
                                      RelaxationPtr rel);

    
     //branching decision
    BranchPtr doBranch_(BranchDirection UpOrDown, ConstVariablePtr v,
                        double bvalue);

    /**
     * Generates secant inequality for y= e^x
     * y>=mx+b where m =  and b = 
     * where l and u are lower and upper bound
     */
    LinearFunctionPtr getExpSec_(VariablePtr x, VariablePtr y, double lb,
                                 double ub, double &rhs);

    //returns the violation for functon y=e^x and takes  input solution vector 
    double getViol_(const ExpCons &cd, const DoubleVector &x) const;


 // Check feasibility.
    bool isFeasible_(ConstSolutionPtr sol, RelaxationPtr relaxation,
                    bool &should_prune, double &inf_meas);

    /**
     * \Initialize relaxation components for a single exp constraint.
     * \Called when relaxation is constructed at a node.
     */
    ModificationPtr relaxExp_(ExpCons &cd, RelaxationPtr rel, bool init);

    // y = exp(x) ('E'), y >= exp(x) ('G'), y <= exp(x) ('L').
    // Tightens xl, xu, yl, yu. Returns true if infeasible.
    bool expBounds_(char sense, VariablePtr ov,
                  double &xl, double &xu, double &yl, double &yu);

    // Round lb, ub inward if v is integer-typed (within eTol_).
    void roundIntBnds_(VariablePtr v, double &lb, double &ub);

    // Apply [lb, ub] to v in problem/relaxation p as VarBoundMods.
    void applyNodeBnds_(VariablePtr v, ProblemPtr p, double lb, double ub,
                      ModVector &mods, bool *changed);



    // For a given y = e^x constraint,
    // derive bounds on y from bounds on x. Also derive bounds on x from bounds
    // on y.
    bool propExpBnds_(ExpConsPtr lcd, bool *changed);

                 

    /**
     * \Update the relaxation for a exp constraint when bounds have changed.
     * \Performs:
     *  \ Recompute/update the secant inequality
     *  \Update linearizations at current variable bounds
     *  \ Append Modifications (mods) so that the B&B node receives them
     * \Called inside relaxNodeInc().
     */
    void updateRelax_(ExpCons &cd, RelaxationPtr rel, DoubleVector &tmpX,
                      DoubleVector &grad, ModVector &mods);

    /// Update problem bounds
    int updatePBnds_(VariablePtr p, double newlb, double newub,
                     bool *changed);

 

    // Apply and record node-local bound updates for the enabled models.
    int tightenNode_(VariablePtr v, double lb, double ub, RelaxationPtr rel,
                     bool *changed, ModVector &p_mods,
                     ModVector &r_mods);

    bool varBndsFromCons_(bool *changed);


     };

}  // namespace Minotaur
#endif  // MINOTAUREXPHANDLER_H
