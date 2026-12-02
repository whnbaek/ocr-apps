/*****************************************************************
 * Streaming Sensor Challenge Problem (SSCP) reference
 * implementation.
 *
 * USAGE: SSCP.exe <Data input file> <Platform position input
 *        file> <Pulse transmission time input file> <Output
 *		  file containing detects>
 *
 * NOTES: The code expects Parameters.txt to be located in the
 * working directory. The Parameters.txt file is
 * described below.
 *
 * Fs: Sample frequency, Hz
 * Fc: Carrier frequency, Hz
 * PRF: Pulse Repetition Frequency, Hz
 * F: Oversampling factor
 * Ix: Number of pixels in x dimension of full image, pixels
 * Iy: Number of pixels in y dimension of full image, pixels
 * Sx: Number of pixels in x dimension of subimage, pixels
 * Sy: Number of pixels in y dimension of subimage, pixels
 * P1: Number of pulses per image
 * S1: Number of samples per pulse
 * r0: Range from platform to scene center, m
 * R0: Range of the zeroth range bin, m
 * Nc: Number of affine registration control points
 * Rc: Range of affine registration
 * Sc: Affine registration neighborhood size
 * Tc: Affine registration correlation threshold
 * Ncor: Coherent Change Detection (CCD) neighborhood size
 * Ncfar: Constant false alarm rate (CFAR) neighborhood size
 * Tcfar: CFAR threshold
 * Nguard: Number of guard cells for CFAR neighborhood
 * NumberImages: Number of images to process
 *
 * Written by: Brian Mulvaney, <brian.mulvaney@gtri.gatech.edu>
 *             Georgia Tech Research Institute
 ****************************************************************/

#include "ocr.h"
#include "rag_ocr.h"
#include "common.h"

#ifndef RAG_IMPLICIT_INPUTS
#include "Parameters.h"
#endif
#ifndef TG_ARCH
#include "argv.h"
#endif

SHARED ocrGuid_t templateList[RAG_TEMPLATE_MAX];
SHARED int templateIndex = 0;

#ifndef TG_ARCH // FIX-ME
#define dram_free(addr,guid)
#define  bsm_free(addr,guid)
#define spad_free(addr,guid)
#endif

#if defined(RAG_DIG_SPOT)
#error
#endif

// main Edt for ocr's runtime to start

ocrGuid_t mainEdt(
	uint32_t paramc, uint64_t *paramv,
	uint32_t depc, ocrEdtDep_t *depv)
{
	int retval;
#ifdef TRACE
ocrPrintf("enter mainEdt paramc %d depc %d\n",paramc,depc);RAG_FLUSH;
#endif
#ifdef TG_ARCH
	void *pInFile, *pInFile2, *pInFile3, *pOutFile;
#else
	FILE *pInFile, *pInFile2, *pInFile3, *pOutFile;
#endif
	struct detects *Y;			// Detects list
#ifndef RAG_IMPLICIT_INPUTS
	extern const char *rag_params_path;
#endif
	struct point **corr_map;		// Correlation map
#ifdef RAG_DIG_SPOT
	struct DigSpotVars dig_spot;		// Digital spotlight variables
#endif
	struct complexData **curImage;		// Current image
	struct complexData **refImage;		// Reference (previous) image

	struct CfarParams cfar_params;		// CFAR parameters
	struct RadarParams radar_params;	// Radar parameters
	struct ImageParams image_params;	// Image parameters
	struct AffineParams affine_params;	// Affine registration parameters

#ifdef RAG_DIG_SPOT
	ocrGuid_t dig_spot_dbg;			// Digital spotlight variables
#endif

	ocrGuid_t cfar_params_dbg;		// CFAR parameters datablock guid
	ocrGuid_t radar_params_dbg;		// Radar parameters datablock guid
	ocrGuid_t image_params_dbg;		// Image parameters datablock guid
	ocrGuid_t affine_params_dbg;		// Affine registration parameters datablock guid

#ifdef RAG_DIG_SPOT
	struct DigSpotVars *dig_spot_ptr;	// Digital spotlight variables
#endif

	struct CfarParams *cfar_params_ptr;	// CFAR parameters
	struct RadarParams *radar_params_ptr;	// Radar parameters
	struct ImageParams *image_params_ptr;	// Image parameters
	struct AffineParams *affine_params_ptr;	// Affine registration parameters

#ifdef RAG_DIG_SPOT
#ifdef TRACE
ocrPrintf("allocate DigSpotVars\n");RAG_FLUSH;
#endif
	dig_spot_ptr = bsm_malloc(&dig_spot_dbg,  sizeof(struct DigSpotVars));
	if(dig_spot_ptr == NULL) {
		ocrPrintf("Error allocating memory for dig_spot data block.\n");RAG_FLUSH;
		xe_exit(1);
	}
#endif

#ifdef RAG_TEST_GUID_WALK
	// create datablock that we don't destroy
	ocrGuid_t rag_dbg; int *rag_ptr = bsm_malloc(&rag_dbg,1024*sizeof(int));
#endif

#ifdef TRACE
ocrPrintf("allocate CfarParams\n");RAG_FLUSH;
#endif
	cfar_params_ptr   = bsm_malloc(&cfar_params_dbg,  sizeof(struct CfarParams));
#ifdef TRACE
ocrPrintf("allocate RadarParams\n");RAG_FLUSH;
#endif
	radar_params_ptr  = bsm_malloc(&radar_params_dbg, sizeof(struct RadarParams));
#ifdef TRACE
ocrPrintf("allocate ImageParams\n");RAG_FLUSH;
#endif
	image_params_ptr  = bsm_malloc(&image_params_dbg, sizeof(struct ImageParams));
#ifdef TRACE
ocrPrintf("allocate AffineParams\n");RAG_FLUSH;
#endif
	affine_params_ptr = bsm_malloc(&affine_params_dbg,sizeof(struct AffineParams));

	if(cfar_params_ptr   == NULL
	|| radar_params_ptr  == NULL
	|| image_params_ptr  == NULL
	|| affine_params_ptr == NULL ) {
		ocrPrintf("Error allocating memory for params blocks.\n");RAG_FLUSH;
		xe_exit(1);
	}

	/* The detects output is written by every build flavor; input paths and
	 * their argv overrides exist only in the runtime-input build. */
	const char *out_detects = argv_4;
	/* Optional knobs, 0 meaning "keep the compiled default". */
	int arg_blk_tile = 0, arg_blk_cfar = 0, arg_blk_affine = 0;
	int write_detects = 0;
#ifndef RAG_IMPLICIT_INPUTS
	/* Data/output paths and the radar-parameter file: compiled defaults
	 * (argv.h macros / Parameters.txt), overridable by program argv
	 * [1]=data [2]=platform positions [3]=pulse times [4]=detects out
	 * [5]=parameter file. */
	const char *in_data = argv_1, *in_platpos = argv_2;
	const char *in_pulsetime = argv_3;
	{
		uint64_t rag_argc = ocrGetArgc(depv[0].ptr);
		/* The four paths are all-or-nothing: a partial argv is a typo, not a
		 * request for the compiled defaults, and taking the defaults there
		 * fails the validation opens below naming paths nobody typed. */
		if( rag_argc > 1 && rag_argc < 5 ) {
			ocrPrintf("USAGE: %s <data file> <platform position file>"
				" <pulse transmission time file> <detects output file>"
				" [parameter file]\n",ocrGetArgv(depv[0].ptr, 0));RAG_FLUSH;
			xe_exit(1);
		}
		if( rag_argc >= 5 ) {
			in_data      = ocrGetArgv(depv[0].ptr, 1);
			in_platpos   = ocrGetArgv(depv[0].ptr, 2);
			in_pulsetime = ocrGetArgv(depv[0].ptr, 3);
			out_detects  = ocrGetArgv(depv[0].ptr, 4);
		}
		if( rag_argc >= 6 )
			rag_params_path = ocrGetArgv(depv[0].ptr, 5);
		/* [6] tile block  [7] detection block  [8] resample block
		 * [9] write the detections file (0/1). */
		if( rag_argc >= 7 ) arg_blk_tile   = atoi(ocrGetArgv(depv[0].ptr, 6));
		if( rag_argc >= 8 ) arg_blk_cfar   = atoi(ocrGetArgv(depv[0].ptr, 7));
		if( rag_argc >= 9 ) arg_blk_affine = atoi(ocrGetArgv(depv[0].ptr, 8));
		if( rag_argc >= 10) write_detects  = atoi(ocrGetArgv(depv[0].ptr, 9));
		if( write_detects != 0 && write_detects != 1 ) {
			ocrPrintf("detects-file switch must be 0 or 1. %d Exiting.\n",write_detects);RAG_FLUSH;
			xe_exit(1);
		}
	}
	/* Validation opens only — fail fast on a bad path.  The handles are not
	 * kept: a FILE* is process-local, so the consuming tasks (ReadData_edt,
	 * post_CFAR_edt) reopen the files on whichever node they execute on;
	 * only the paths travel (file_args block / post_CFAR paramv). */
	pInFile  = NULL;
	pInFile2 = NULL;
	pInFile3 = NULL;
#ifdef TRACE_LVL_1
ocrPrintf("// SAR data\n");RAG_FLUSH;
#endif
	if( (pInFile = fopen(in_data, "rb")) == NULL ) {
		ocrPrintf("Error opening %s\n", in_data);
		xe_exit(1);
	}
	fclose(pInFile);

#ifdef TRACE_LVL_1
ocrPrintf("// Platform positions\n");RAG_FLUSH;
#endif
	if( (pInFile2 = fopen(in_platpos, "rb")) == NULL ) {
		ocrPrintf("Error opening %s\n", in_platpos);
		xe_exit(1);
	}
	fclose(pInFile2);

#ifdef TRACE_LVL_1
ocrPrintf("// Pulse transmission timestamps\n");RAG_FLUSH;
#endif
	if( (pInFile3 = fopen(in_pulsetime, "rb")) == NULL ) {
		ocrPrintf("Error opening %s\n", in_pulsetime);
		xe_exit(1);
	}
	fclose(pInFile3);

#endif // RAG_IMPLICIT_INPUTS

	switch(ReadParams(&radar_params, &image_params, &affine_params, &cfar_params)) {
	  case 0: break;
	  case 1:
		  ocrPrintf("Unable to open Parameters.txt\n");RAG_FLUSH;
		  xe_exit(1);
	  case 2:
		  ocrPrintf("Parameters.txt does not adhere to expected format.\n");RAG_FLUSH;
		  xe_exit(1);
	  default:
		  ocrPrintf("Unexpected return value from ReadParams.\n");RAG_FLUSH;
		  xe_exit(1);
	}

	/* Blocking factors: the compiled value is the default and, where a task
	 * sizes automatic storage from it, also the maximum -- a larger one would
	 * overrun that storage, so it is refused here rather than discovered as a
	 * corrupted stack. */
#ifdef RAG_NEW_BLK_SIZE
	image_params.blk_tile = RAG_NEW_BLK_SIZE;
#else
	image_params.blk_tile = 0;
#endif
#ifdef RAG_CFAR_BLK_SIZE
	image_params.blk_cfar = RAG_CFAR_BLK_SIZE;
#else
	image_params.blk_cfar = image_params.blk_tile;
#endif
#ifdef RAG_AFFINE_BLK_SIZE
	image_params.blk_affine = RAG_AFFINE_BLK_SIZE;
#else
	image_params.blk_affine = image_params.blk_tile;
#endif
	if( arg_blk_tile ) {
		if( arg_blk_tile < 1 || arg_blk_tile > image_params.Ix ) {
			ocrPrintf("tile block %d outside [1,%d]. Exiting.\n",arg_blk_tile,image_params.Ix);RAG_FLUSH;
			xe_exit(1);
		}
		image_params.blk_tile = arg_blk_tile;
	}
	if( arg_blk_cfar ) {
#ifdef RAG_CFAR_BLK_SIZE
		if( arg_blk_cfar < 1 || arg_blk_cfar > RAG_CFAR_BLK_SIZE ) {
			ocrPrintf("detection block %d outside [1,%d]. Exiting.\n",arg_blk_cfar,RAG_CFAR_BLK_SIZE);RAG_FLUSH;
			xe_exit(1);
		}
#else
		if( arg_blk_cfar < 1 ) {
			ocrPrintf("detection block %d must be positive. Exiting.\n",arg_blk_cfar);RAG_FLUSH;
			xe_exit(1);
		}
#endif
		image_params.blk_cfar = arg_blk_cfar;
	}
	if( arg_blk_affine ) {
#ifdef RAG_AFFINE_BLK_SIZE
		if( arg_blk_affine < 1 || arg_blk_affine > RAG_AFFINE_BLK_SIZE ) {
			ocrPrintf("resample block %d outside [1,%d]. Exiting.\n",arg_blk_affine,RAG_AFFINE_BLK_SIZE);RAG_FLUSH;
			xe_exit(1);
		}
#else
		if( arg_blk_affine < 1 ) {
			ocrPrintf("resample block %d must be positive. Exiting.\n",arg_blk_affine);RAG_FLUSH;
			xe_exit(1);
		}
#endif
		image_params.blk_affine = arg_blk_affine;
	}

#ifdef TG_ARCH
	pOutFile = NULL;
#else
#ifdef TRACE_LVL_1
ocrPrintf("// Detects.txt\n");RAG_FLUSH;
#endif
	/* Validation open only — post_CFAR_edt reopens the path on its node.
	 * Nothing is opened when the file is not going to be written. */
	if( write_detects ) {
		if( (pOutFile = fopen(out_detects, "wb")) == NULL ) {
			ocrPrintf("Error opening %s\n", out_detects);RAG_FLUSH;
			xe_exit(1);
		}
		fclose(pOutFile);
	}
#endif // TG_ARCH

#ifdef TRACE_LVL_1
ocrPrintf("// Ensure all window sizes are odd\n");RAG_FLUSH;
#endif
	if( !(affine_params.Sc % 2) ) {
		ocrPrintf("Sc must be odd. %d Exiting.\n",affine_params.Sc);RAG_FLUSH;
		xe_exit(1);
	}

	if( !(image_params.Ncor % 2) ) {
		ocrPrintf("Ncor must be odd. %d Exiting.\n",image_params.Ncor);RAG_FLUSH;
		xe_exit(1);
	}

	if( !(cfar_params.Ncfar % 2) ) {
		ocrPrintf("Ncfar must be odd. %d Exiting.\n",cfar_params.Ncfar);RAG_FLUSH;
		xe_exit(1);
	}

	if( !(cfar_params.Nguard % 2) ) {
		ocrPrintf("Nguard must be odd. %d Exiting.\n",cfar_params.Nguard);RAG_FLUSH;
		xe_exit(1);
	}

#ifdef TRACE_LVL_1
ocrPrintf("// Calculate dependent variables\n");RAG_FLUSH;
#endif
	image_params.TF = image_params.Ix/image_params.Sx;
#ifdef RAG_PURE_FLOAT
	image_params.dr = c_mks_mps/radar_params.fs/2.0f/((float)image_params.F);
#else
	image_params.dr = c_mks_mps/radar_params.fs/2.0/image_params.F;
#endif
	image_params.P2 = image_params.P1/image_params.TF;
	image_params.S2 = image_params.S1/image_params.TF;

#ifdef TRACE_LVL_1
ocrPrintf("// TF > 1 implies digital spotlighting, TF = 1 implies no digital spotlighting\n");RAG_FLUSH;
#endif
	if(image_params.TF > 1) {
#ifndef RAG_DIG_SPOT
		ocrPrintf("!!! DIGITAL SPOTLIGHTING NOT YET SUPPORTED !!!\n");RAG_FLUSH;
		xe_exit(1);
#else	// RAG_DIG_SPOT
#ifdef TRACE_LVL_1
ocrPrintf("// TF > 1 implies digital spotlighting\n");RAG_FLUSH;
#endif
		image_params.P3 = image_params.P2;
		image_params.S3 = image_params.S2;
#ifdef TRACE_LVL_1
ocrPrintf("// Calculate new zeroth range bin\n");RAG_FLUSH;
#endif
		radar_params.R0_prime = radar_params.r0 - (radar_params.r0 - radar_params.R0)/image_params.TF;
#ifdef TRACE_LVL_1
ocrPrintf("// Allocate memory for variables needed to perform digital spotlighting\n");RAG_FLUSH;
#endif
		dig_spot.freqVec = (float*)malloc(image_params.S1*sizeof(float));
		if(dig_spot.freqVec == NULL) {
			ocrPrintf("Unable to allocate memory for freqVec.\n");RAG_FLUSH;
			xe_exit(1);
		}

		dig_spot.filtOut = (struct complexData*)malloc(image_params.P2*sizeof(struct complexData));
		if(dig_spot.filtOut == NULL) {
			ocrPrintf("Unable to allocate memory for filtOut.\n");RAG_FLUSH;
			xe_exit(1);
		}

		dig_spot.X2 = (struct complexData**)malloc(image_params.P1*sizeof(struct complexData*));
		if(dig_spot.X2 == NULL) {
			ocrPrintf("Error allocating memory for X2.\n");RAG_FLUSH;
			xe_exit(1);
		}
		for(int n=0; n<image_params.P1; n++) {
			dig_spot.X2[n] = (struct complexData*)malloc(image_params.S1*sizeof(struct complexData));
			if (dig_spot.X2[n] == NULL) {
				ocrPrintf("Error allocating memory for X2.\n");RAG_FLUSH;
				xe_exit(1);
			}
		}

		dig_spot.X3 = (struct complexData**)malloc(image_params.P1*sizeof(struct complexData*));
		if(dig_spot.X3 == NULL) {
			ocrPrintf("Error allocating memory for X3.\n");RAG_FLUSH;
			xe_exit(1);
		}
		for(int n=0; n<image_params.P1; n++) {
			dig_spot.X3[n] = (struct complexData*)malloc(image_params.S2*sizeof(struct complexData));
			if (dig_spot.X3[n] == NULL) {
				ocrPrintf("Error allocating memory for X3.\n");RAG_FLUSH;
				xe_exit(1);
			}
		}

		dig_spot.X4 = (struct complexData**)malloc(image_params.P2*sizeof(struct complexData*));
		if(dig_spot.X4 == NULL) {
			ocrPrintf("Error allocating memory for X4.\n");RAG_FLUSH;
			xe_exit(1);
		}
		for(int n=0; n<image_params.P2; n++) {
			dig_spot.X4[n] = (struct complexData*)malloc(image_params.S2*sizeof(struct complexData));
			if (dig_spot.X4[n] == NULL) {
				ocrPrintf("Error allocating memory for X4.\n");RAG_FLUSH;
				xe_exit(1);
			}
		}

		dig_spot.tmpVector = (struct complexData*)malloc(image_params.P1*sizeof(struct complexData));
		if(dig_spot.tmpVector == NULL) {
			ocrPrintf("Unable to allocate memory for tmpVector.\n");RAG_FLUSH;
			xe_exit(1);
		}

		dig_spot.Pt2 = (float **)malloc(image_params.P2*sizeof(float*));
		if(dig_spot.Pt2 == NULL) {
			ocrPrintf("Error allocating memory for Pt2.\n");RAG_FLUSH;
			xe_exit(1);
		}
		for(int n=0; n<image_params.P2; n++) {
			dig_spot.Pt2[n] = (float*)malloc(3*sizeof(float));
			if (dig_spot.Pt2[n] == NULL) {
				ocrPrintf("Error allocating memory for Pt2.\n");RAG_FLUSH;
				xe_exit(1);
			}
		}
#ifdef TRACE_LVL_1
ocrPrintf("// Create frequency vector (positive freqs followed by negative freqs)\n");RAG_FLUSH;
#endif
		dig_spot.freqVec[0] = 0;
		if( !(image_params.S1 % 2) )
		{	// S1 even
			for(int n=1; n<image_params.S1/2; n++)
			{
				dig_spot.freqVec[n] = n*(radar_params.fs/image_params.S1);
				dig_spot.freqVec[image_params.S1-n] = -n*(radar_params.fs/image_params.S1);
			}
			dig_spot.freqVec[image_params.S1/2] = -radar_params.fs/2;
		}
		else
		{	// S1 odd
			for(int n=1; n<=image_params.S1/2; n++)
			{
				dig_spot.freqVec[n] = n*(radar_params.fs/image_params.S1);
				dig_spot.freqVec[image_params.S1-n] = -n*(radar_params.fs/image_params.S1);
			}
		}
#endif // RAG_DIG_SPOT
	} else {
#ifdef TRACE_LVL_1
ocrPrintf("// TF = 1 implies no digital spotlighting\n");RAG_FLUSH;
#endif
		image_params.P3 = image_params.P1;
		image_params.S3 = image_params.S1;
	}

	image_params.S4 = (int)ceilf(image_params.F*image_params.S3);
#ifdef DEBUG_LVL_5
ocrPrintf("// check ceilf S4 %d F %d S3 %d\n",image_params.S4,image_params.F,image_params.S3);RAG_FLUSH;
#endif

#ifdef TRACE_LVL_1
ocrPrintf("// Allocate memory for axis vectors\n");RAG_FLUSH;
#endif
        ocrGuid_t image_params_xr_dbg;
        ocrGuid_t image_params_yr_dbg;
	image_params.xr = (float*)bsm_malloc(&image_params_xr_dbg,image_params.Ix*sizeof(float));
	image_params.yr = (float*)bsm_malloc(&image_params_yr_dbg,image_params.Iy*sizeof(float));
	if(image_params.xr == NULL || image_params.yr == NULL) {
		ocrPrintf("Error allocating memory for axis vectors.\n");RAG_FLUSH;
		xe_exit(1);
	}

#ifdef TRACE_LVL_1
ocrPrintf("// Create axis vectors\n");RAG_FLUSH;
#endif
	for(int i=0; i<image_params.Ix; i++) {
		image_params.xr[i] = (i - floorf((float)image_params.Ix/2))*image_params.dr;
	}
	for(int i=0; i<image_params.Iy; i++) {
		image_params.yr[i] = (i - floorf((float)image_params.Iy/2))*image_params.dr;
	}

#ifdef TRACE_LVL_1
ocrPrintf("// Allocate memory for pulse compressed SAR data\n");RAG_FLUSH;
#endif
        struct complexData **X; ocrGuid_t X_dbg;
#ifdef RAG_DRAM
	X = (struct complexData **)dram_malloc(&X_dbg,(image_params.P1)*sizeof(struct complexData *)
							   +(image_params.P1)*(image_params.S1)*sizeof(struct complexData));
#else
	X = (struct complexData **) bsm_malloc(&X_dbg,(image_params.P1)*sizeof(struct complexData *)
							   +(image_params.P1)*(image_params.S1)*sizeof(struct complexData));
#endif
	if(X == NULL) {
		ocrPrintf("Error allocating memory for X.\n");RAG_FLUSH;
		xe_exit(1);
	}
        struct complexData *X_data_ptr = (struct complexData *)&X[image_params.P1];
	if ( X_data_ptr == NULL) {
		ocrPrintf("Unable to allocate memory for X.\n");RAG_FLUSH;
		xe_exit(1);
	}
	for(int i=0; i<image_params.P1; i++) {
		X[i] = X_data_ptr + i*image_params.S1;
	}

#ifdef TRACE_LVL_1
ocrPrintf("// Allocate memory for transmitter positions at each pulse\n");RAG_FLUSH;
#endif
	float **Pt; ocrGuid_t Pt_dbg;
#ifdef RAG_DRAM
	Pt = (float **)dram_malloc(&Pt_dbg,(image_params.P1)*sizeof(float *)
					  +(image_params.P1)*3*sizeof(float));
#else
	Pt = (float **) bsm_malloc(&Pt_dbg,(image_params.P1)*sizeof(float *)
					  +(image_params.P1)*3*sizeof(float));
#endif
	if(Pt == NULL) {
		ocrPrintf("Error allocating memory for Pt.\n");RAG_FLUSH;
		xe_exit(1);
	}
	float * Pt_data_ptr = (float *)&Pt[image_params.P1];
	if( Pt_data_ptr == NULL) {
		ocrPrintf("Unable allocate memory for Pt.\n");RAG_FLUSH;
		xe_exit(1);
	}
	for(int i=0; i<image_params.P1; i++) {
		Pt[i] = Pt_data_ptr + i*3;
	}

#ifdef TRACE_LVL_1
ocrPrintf("// Allocate memory for timestamp of pulse transmissions\n");RAG_FLUSH;
#endif
	float *Tp; ocrGuid_t Tp_dbg;
#ifdef RAG_DRAM
	Tp = (float*)dram_malloc(&Tp_dbg,image_params.P1*sizeof(float));
#else
	Tp = (float*) bsm_malloc(&Tp_dbg,image_params.P1*sizeof(float));
#endif
	if(Tp == NULL) {
		ocrPrintf("Error allocating memory for Tp.\n");RAG_FLUSH;
		xe_exit(1);
	}

#ifdef TRACE_LVL_1
ocrPrintf("// Allocate memory for current image\n");RAG_FLUSH;
#endif
	ocrGuid_t curImage_dbg;
#ifdef RAG_DRAM
	curImage = (struct complexData **)dram_malloc(&curImage_dbg,(image_params.Iy)*sizeof(struct complexData *)
								   +(image_params.Iy)*(image_params.Ix)*sizeof(struct complexData));
#else
	curImage = (struct complexData **) bsm_malloc(&curImage_dbg,(image_params.Iy)*sizeof(struct complexData *)
								   +(image_params.Iy)*(image_params.Ix)*sizeof(struct complexData));
#endif
	if( curImage == NULL) {
		ocrPrintf("Error allocating memory for curImage.\n");RAG_FLUSH;
		xe_exit(1);
	}
	struct complexData *curImage_data_ptr = (struct complexData *)&curImage[image_params.Iy];
	if (curImage_data_ptr == NULL) {
		ocrPrintf("Unable to allocate memory for curImage.\n");RAG_FLUSH;
		xe_exit(1);
	}
	for(int i=0; i<image_params.Iy; i++) {
		curImage[i] = curImage_data_ptr + i*image_params.Ix;
	}
#ifdef TRACE_LVL_1
ocrPrintf("// Allocate memory for reference image\n");RAG_FLUSH;
#endif
	ocrGuid_t refImage_dbg;
#ifdef RAG_DRAM
	refImage = (struct complexData **)dram_malloc(&refImage_dbg,(image_params.Iy)*sizeof(struct complexData *)
								   +(image_params.Iy)*(image_params.Ix)*sizeof(struct complexData));
#else
	refImage = (struct complexData **) bsm_malloc(&refImage_dbg,(image_params.Iy)*sizeof(struct complexData *)
								   +(image_params.Iy)*(image_params.Ix)*sizeof(struct complexData));
#endif
	if(refImage == NULL) {
		ocrPrintf("Error allocating memory for refImage.\n");RAG_FLUSH;
		xe_exit(1);
	}
	struct complexData *refImage_data_ptr = (struct complexData *)&refImage[image_params.Iy];
	if (refImage_data_ptr == NULL) {
		ocrPrintf("Unable to allocate memory for refImage.\n");RAG_FLUSH;
		xe_exit(1);
	}
	for(int i=0; i<image_params.Iy; i++) {
		refImage[i] = refImage_data_ptr + i*image_params.Ix;
	}
#ifdef TRACE_LVL_1
ocrPrintf("// Allocate memory for correlation map\n");RAG_FLUSH;
#endif
	ocrGuid_t corr_map_dbg;
#ifdef RAG_DRAM
	corr_map = (struct point**)dram_malloc(&corr_map_dbg,(image_params.Iy-image_params.Ncor+1)*sizeof(struct point *)
							    +(image_params.Iy-image_params.Ncor+1)*(image_params.Ix-image_params.Ncor+1)*sizeof(struct point));
#else
	corr_map = (struct point**) bsm_malloc(&corr_map_dbg,(image_params.Iy-image_params.Ncor+1)*sizeof(struct point *)
							    +(image_params.Iy-image_params.Ncor+1)*(image_params.Ix-image_params.Ncor+1)*sizeof(struct point));
#endif
	if(corr_map == NULL) {
		ocrPrintf("Error allocating memory for correlation map.\n");RAG_FLUSH;
		xe_exit(1);
	}
	struct point *corr_map_data_ptr = (struct point *)&corr_map[(image_params.Iy-image_params.Ncor+1)];
	if (corr_map_data_ptr == NULL) {
		ocrPrintf("Unable to allocate memory for correlation map.\n");RAG_FLUSH;
		xe_exit(1);
	}
	for(int i=0; i<image_params.Iy-image_params.Ncor+1; i++)
	{
		corr_map[i] = corr_map_data_ptr + i*(image_params.Ix-image_params.Ncor+1);
	}
#ifdef TRACE_LVL_1
ocrPrintf("// Allocate memory for detection list\n");RAG_FLUSH;
#endif
	ocrGuid_t Y_dbg;
	Y = (struct detects*)bsm_malloc(&Y_dbg,(image_params.Iy-image_params.Ncor-cfar_params.Ncfar+2)*(image_params.Ix-image_params.Ncor-cfar_params.Ncfar+2)*sizeof(struct detects));
	if(Y == NULL) {
		ocrPrintf("Error allocating memory for detection list.\n");RAG_FLUSH;
		xe_exit(1);
	}
////////////////////////////////////////////////////////////////////////////
//  DONE WITH INITIALIZATION OF PARAMETER DATA, PUT DATA INTO DATA BLOCKS //
////////////////////////////////////////////////////////////////////////////
#ifdef RAG_DIG_SPOT
	SPADtoBSM(dig_spot_ptr     , &dig_spot     , sizeof(struct DigSpotVars));
#endif

	SPADtoBSM(cfar_params_ptr  , &cfar_params  , sizeof(struct CfarParams));
	SPADtoBSM(radar_params_ptr , &radar_params , sizeof(struct RadarParams));
	SPADtoBSM(image_params_ptr , &image_params , sizeof(struct ImageParams));
	SPADtoBSM(affine_params_ptr, &affine_params, sizeof(struct AffineParams));

	struct file_args_t file_args_lcl, *file_args_ptr;
	ocrGuid_t file_args_dbg;
#ifdef TG_ARCH
	file_args_lcl.pInFile  = pInFile;
	file_args_lcl.pInFile2 = pInFile2;
	file_args_lcl.pInFile3 = pInFile3;
	file_args_lcl.pOutFile = pOutFile;
#else
	/* Paths only — each consuming task reopens on its own node. */
	memset(&file_args_lcl, 0, sizeof(file_args_lcl));
#ifndef RAG_IMPLICIT_INPUTS
	strncpy(file_args_lcl.in_data,      in_data,      RAG_PATH_MAX-1);
	strncpy(file_args_lcl.in_platpos,   in_platpos,   RAG_PATH_MAX-1);
	strncpy(file_args_lcl.in_pulsetime, in_pulsetime, RAG_PATH_MAX-1);
#endif
	strncpy(file_args_lcl.out_detects,  out_detects,  RAG_PATH_MAX-1);
#endif
	file_args_lcl.write_detects = write_detects;
	file_args_ptr = (struct file_args_t *)bsm_malloc(&file_args_dbg,sizeof(struct file_args_t));
	if(file_args_ptr == NULL) {
		ocrPrintf("Error allocating memory for file_args.\n");RAG_FLUSH;
		xe_exit(1);
	}
	SPADtoBSM(file_args_ptr    , &file_args_lcl, sizeof(struct file_args_t));

	// A block is handed on only after its creator released it.
	retval = ocrDbRelease(cfar_params_dbg); assert(retval==0);
	retval = ocrDbRelease(radar_params_dbg); assert(retval==0);
	retval = ocrDbRelease(image_params_dbg); assert(retval==0);
	retval = ocrDbRelease(affine_params_dbg); assert(retval==0);
	retval = ocrDbRelease(image_params_xr_dbg); assert(retval==0);
	retval = ocrDbRelease(image_params_yr_dbg); assert(retval==0);
	retval = ocrDbRelease(X_dbg); assert(retval==0);
	retval = ocrDbRelease(Pt_dbg); assert(retval==0);
	retval = ocrDbRelease(Tp_dbg); assert(retval==0);
	retval = ocrDbRelease(curImage_dbg); assert(retval==0);
	retval = ocrDbRelease(refImage_dbg); assert(retval==0);
	retval = ocrDbRelease(corr_map_dbg); assert(retval==0);
	retval = ocrDbRelease(Y_dbg); assert(retval==0);
	retval = ocrDbRelease(file_args_dbg); assert(retval==0);

//////////////////////////////////////////////////////////////////////////
//   Create all the first level edts                                    //
//////////////////////////////////////////////////////////////////////////
#ifdef TRACE_LVL_1
ocrPrintf("// create a template for post_main_edt function\n");RAG_FLUSH;
#endif
	ocrGuid_t post_main_clg;
	extern ocrGuid_t post_main_edt(uint32_t paramc, uint64_t *paramv, uint32_t depc, ocrEdtDep_t *depv);
	retval = ocrEdtTemplateCreate(
			&post_main_clg,		// ocrGuid_t *new_guid
			 post_main_edt,		// ocr_edt_ptr func_ptr
			0,			// paramc
			15);			// depc
	assert(retval==0);
	RAG_TEMPLATE_REGISTER(post_main_clg);

#ifdef TRACE_LVL_1
ocrPrintf("// create an edt for post_main_edt\n");RAG_FLUSH;
#endif
	ocrGuid_t post_main_scg;
	retval = ocrEdtCreate(
			&post_main_scg,		// *created_edt_guid
			 post_main_clg,		// edt_template_guid
			EDT_PARAM_DEF,		// paramc
			NULL,			// *paramv
			EDT_PARAM_DEF,		// depc
			NULL,			// *depv
			EDT_PROP_NONE,		// properties
			NULL_HINT,		// affinity
			NULL);			// *outputEvent
	assert(retval==0);

#ifdef TRACE_LVL_1
ocrPrintf("// provide the arguments to post_main_edt.\n");RAG_FLUSH;
#endif

RAG_DEF_MACRO_PASS_RO(post_main_scg,struct detects *,NULL,NULL,NULL,Y_dbg,0);
RAG_DEF_MACRO_SPAD_RO(post_main_scg,struct ImageParams *,NULL,NULL,NULL,image_params_dbg,1);
RAG_DEF_MACRO_PASS_RO(post_main_scg,float *,NULL,NULL,NULL,image_params_yr_dbg,2);
RAG_DEF_MACRO_PASS_RO(post_main_scg,float *,NULL,NULL,NULL,image_params_xr_dbg,3);
RAG_DEF_MACRO_SPAD_RO(post_main_scg,struct RadarParams *,NULL,NULL,NULL,radar_params_dbg,4);
RAG_DEF_MACRO_SPAD_RO(post_main_scg,struct AffineParams *,NULL,NULL,NULL,affine_params_dbg,5);
RAG_DEF_MACRO_SPAD_RO(post_main_scg,struct Cfar_params *,NULL,NULL,NULL,cfar_params_dbg,6);
RAG_DEF_MACRO_BSM_RO( post_main_scg,struct complexData **,curImage,NULL,NULL,curImage_dbg,7);
RAG_DEF_MACRO_BSM_RO( post_main_scg,struct complexData **,refImage,NULL,NULL,refImage_dbg,8);
RAG_DEF_MACRO_BSM_RO( post_main_scg,struct point **,corr_map,NULL,NULL,corr_map_dbg,9);
RAG_DEF_MACRO_BSM_RO( post_main_scg,struct complexData **,NULL,NULL,NULL,X_dbg,10);
RAG_DEF_MACRO_BSM_RO( post_main_scg,struct float **,NULL,NULL,NULL,Pt_dbg,11);
RAG_DEF_MACRO_BSM_RO( post_main_scg,struct float *,NULL,NULL,NULL,Tp_dbg,12);
RAG_DEF_MACRO_SPAD_RO(post_main_scg,struct file_args_t,NULL,NULL,NULL,file_args_dbg,13);

#ifdef TRACE_LVL_1
ocrPrintf("// create a template for main_body_edt function\n");RAG_FLUSH;
#endif
	ocrGuid_t main_body_clg;
	extern ocrGuid_t main_body_edt(uint32_t paramc, uint64_t *paramv, uint32_t depc, ocrEdtDep_t *depv);
	retval = ocrEdtTemplateCreate(
			&main_body_clg,		// ocrGuid_t *new_guid
			 main_body_edt,		// ocr_edt_ptr func_ptr
			PRMNUM(mainBody),			// paramc
			12);			// depc
	assert(retval==0);
	RAG_TEMPLATE_REGISTER(main_body_clg);

#ifdef TRACE_LVL_1
ocrPrintf("// create an edt for main_body_edt\n");RAG_FLUSH;
#endif
	ocrGuid_t main_body_scg, main_body_evg;
    mainBodyPRM_t mainBodyParamv;
    mainBodyParamv.post_main_scg = post_main_scg;
{
	retval = ocrEdtCreate(
			&main_body_scg,		// *created_edt_guid
			 main_body_clg,		// edt_template_guid
			EDT_PARAM_DEF,		// paramc
			(u64 *)&mainBodyParamv,			// *paramv
			EDT_PARAM_DEF,		// depc
			NULL,			// *depv
			EDT_PROP_FINISH,	// properties
			NULL_HINT,		// affinity
			&main_body_evg);	// *outputEvent
}
	assert(retval==0);

#ifdef TRACE_LVL_1
ocrPrintf("// main_body_scg = %ld\n",main_body_scg);RAG_FLUSH;
#endif

#ifdef TRACE_LVL_1
ocrPrintf("// provide the arguments to main_body_edt.\n");RAG_FLUSH;
#endif

RAG_DEF_MACRO_BSM( post_main_scg,NULL,NULL,NULL,NULL,main_body_evg,14);

RAG_DEF_MACRO_BSM_RO( main_body_scg,struct complexData **,curImage,NULL,NULL,curImage_dbg,0);
RAG_DEF_MACRO_BSM_RO( main_body_scg,struct complexData **,refImage,NULL,NULL,refImage_dbg,1);
RAG_DEF_MACRO_SPAD_RO(main_body_scg,struct ImageParams *,image_params,image_params_ptr,image_params_lcl,image_params_dbg,2);
RAG_DEF_MACRO_SPAD_RO(main_body_scg,struct RadarParams *,radar_params,radar_params_ptr,radar_params_lcl,radar_params_dbg,3);
RAG_DEF_MACRO_SPAD_RO(main_body_scg,struct AffineParams *,affine_params,affine_params_ptr,affine_params_lcl,affine_params_dbg,4);
RAG_DEF_MACRO_SPAD_RO(main_body_scg,struct Cfar_params *,NULL,NULL,NULL,cfar_params_dbg,5);
RAG_DEF_MACRO_BSM_RO( main_body_scg,struct point **,corr_map,NULL,NULL,corr_map_dbg,6);
RAG_DEF_MACRO_BSM_RO( main_body_scg,struct complexData **,NULL,NULL,NULL,X_dbg,7);
RAG_DEF_MACRO_BSM_RO( main_body_scg,float **,NULL,NULL,NULL,Pt_dbg,8);
RAG_DEF_MACRO_BSM_RO( main_body_scg,float *,NULL,NULL,NULL,Tp_dbg,9);
RAG_DEF_MACRO_PASS_RO(main_body_scg,struct detects *,NULL,NULL,NULL,Y_dbg,10);
RAG_DEF_MACRO_BSM_RO( main_body_scg,struct file_args_t,NULL,NULL,NULL,file_args_dbg,11);

#ifdef TRACE_LVL_1
ocrPrintf("// leave mainEdt\n");RAG_FLUSH;
#endif
	return NULL_GUID;
}
//////////////////////////////////////////////////////////////////////////
ocrGuid_t main_body_edt(uint32_t paramc, uint64_t *paramv, uint32_t depc, ocrEdtDep_t *depv)
{
	int retval;
    mainBodyPRM_t *mainBodyParamvIn = (mainBodyPRM_t *)paramv;
#ifdef TRACE_LVL_1
ocrPrintf("// enter main_body_edt\n");RAG_FLUSH;
#endif
	assert(paramc == PRMNUM(mainBody));
	ocrGuid_t post_main_scg = mainBodyParamvIn->post_main_scg;

	assert(depc==12);
RAG_REF_MACRO_BSM( struct complexData **,curImage,NULL,NULL,curImage_dbg,0);
RAG_REF_MACRO_BSM( struct complexData **,refImage,NULL,NULL,refImage_dbg,1);
RAG_REF_MACRO_SPAD(struct ImageParams,image_params,image_params_ptr,image_params_lcl,image_params_dbg,2);
RAG_REF_MACRO_SPAD(struct RadarParams,radar_params,radar_params_ptr,radar_params_lcl,radar_params_dbg,3);
RAG_REF_MACRO_SPAD(struct AffineParams,affine_params,affine_params_ptr,affine_params_lcl,affine_params_dbg,4);
RAG_REF_MACRO_SPAD(struct CfarParams,cfar_params,cfar_params_ptr,cfar_params_lcl,cfar_params_dbg,5);
RAG_REF_MACRO_BSM( struct point **,corr_map,NULL,NULL,corr_map_dbg,6);
RAG_REF_MACRO_BSM( struct complexData **,X,NULL,NULL,X_dbg,7);
RAG_REF_MACRO_BSM( float **,Pt,NULL,NULL,Pt_dbg,8);
RAG_REF_MACRO_BSM( float *,Tp,NULL,NULL,Tp_dbg,9);
RAG_REF_MACRO_BSM( struct detects *,Y,NULL,NULL,Y_dbg,10);
RAG_REF_MACRO_SPAD(struct file_args_t,file_args,file_args_ptr,file_args_lcl,file_args_dbg,11);

#ifdef TRACE_LVL_1
ocrPrintf("// create a template for ReadData_edt\n");RAG_FLUSH;
#endif
	ocrGuid_t ReadData_clg;
	extern ocrGuid_t ReadData_edt(uint32_t paramc, uint64_t *paramv, uint32_t depc, ocrEdtDep_t *depv);
	retval = ocrEdtTemplateCreate(
			&ReadData_clg,		// ocrGuid_t *new_guid
			 ReadData_edt,		// ocr_edt_ptr func_ptr
			PRMNUM(readData),			// paramc
			5);			// depc
	assert(retval==0);
	RAG_TEMPLATE_REGISTER(ReadData_clg);

#ifdef TRACE_LVL_1
ocrPrintf("// create a template for FormImage_edt\n");RAG_FLUSH;
#endif
	ocrGuid_t FormImage_clg;
	extern ocrGuid_t FormImage_edt(uint32_t paramc, uint64_t *paramv, uint32_t depc, ocrEdtDep_t *depv);
	retval = ocrEdtTemplateCreate(
			&FormImage_clg,		// ocrGuid_t *new_guid
			 FormImage_edt,		// ocr_edt_ptr func_ptr
			PRMNUM(formImage),			// paramc
#ifdef RAG_DIG_SPOT
			8			// depc
#else
			7			// depc
#endif
		);
	assert(retval==0);
	RAG_TEMPLATE_REGISTER(FormImage_clg);

#ifdef TRACE_LVL_1
ocrPrintf("// create a template for Affine_edt function\n");RAG_FLUSH;
#endif
	ocrGuid_t Affine_clg;
	extern ocrGuid_t Affine_edt(uint32_t paramc, uint64_t *paramv, uint32_t depc, ocrEdtDep_t *depv);
	retval = ocrEdtTemplateCreate(
			&Affine_clg,		// ocrGuid_t *new_guid
			 Affine_edt,		// ocr_edt_ptr func_ptr
			PRMNUM(affine),			// paramc
			4);			// depc
	assert(retval==0);
	RAG_TEMPLATE_REGISTER(Affine_clg);

#ifdef TRACE_LVL_1
ocrPrintf("// create a template for post_Affine_edt function\n");RAG_FLUSH;
#endif
	ocrGuid_t post_Affine_clg;
	extern ocrGuid_t post_Affine_edt(uint32_t paramc, uint64_t *paramv, uint32_t depc, ocrEdtDep_t *depv);
	retval = ocrEdtTemplateCreate(
			&post_Affine_clg,	// ocrGuid_t *new_guid
			 post_Affine_edt,	// ocr_edt_ptr func_ptr
			0,			// paramc
			5);			// depc
	assert(retval==0);
	RAG_TEMPLATE_REGISTER(post_Affine_clg);

#ifdef TRACE_LVL_1
ocrPrintf("// create a template for post_affine_async_1_edt function\n");RAG_FLUSH;
#endif
	ocrGuid_t post_affine_async_1_clg;
	extern ocrGuid_t post_affine_async_1_edt(uint32_t paramc, uint64_t *paramv, uint32_t depc, ocrEdtDep_t *depv);
	retval = ocrEdtTemplateCreate(
			&post_affine_async_1_clg,	// ocrGuid_t *new_guid
			 post_affine_async_1_edt,	// ocr_edt_ptr func_ptr
			PRMNUM(postAffineAsync),				// paramc
			9);				// depc
	assert(retval==0);
	RAG_TEMPLATE_REGISTER(post_affine_async_1_clg);

#ifdef TRACE_LVL_1
ocrPrintf("// create a template for post_affine_async_2_edt function\n");RAG_FLUSH;
#endif
	ocrGuid_t post_affine_async_2_clg;
	extern ocrGuid_t post_affine_async_2_edt(uint32_t paramc, uint64_t *paramv, uint32_t depc, ocrEdtDep_t *depv);
	retval = ocrEdtTemplateCreate(
			&post_affine_async_2_clg,	// ocrGuid_t *new_guid
			 post_affine_async_2_edt,	// ocr_edt_ptr func_ptr
			0,				// paramc
			9);				// depc
	assert(retval==0);
	RAG_TEMPLATE_REGISTER(post_affine_async_2_clg);

#ifdef TRACE_LVL_1
ocrPrintf("// create a template for CCD_edt function\n");RAG_FLUSH;
#endif
	ocrGuid_t CCD_clg;
	extern ocrGuid_t CCD_edt(uint32_t paramc, uint64_t *paramv, uint32_t depc, ocrEdtDep_t *depv);
	retval = ocrEdtTemplateCreate(
			&CCD_clg,		// ocrGuid_t *new_guid
			 CCD_edt,		// ocr_edt_ptr func_ptr
			0,			// paramc
			5);			// depc
	assert(retval==0);
	RAG_TEMPLATE_REGISTER(CCD_clg);

#ifdef TRACE_LVL_1
ocrPrintf("// create a template for post_CFAR function\n");RAG_FLUSH;
#endif
	ocrGuid_t post_CFAR_clg;
	retval = ocrEdtTemplateCreate(
			&post_CFAR_clg,		// ocrGuid_t *new_guid
			 post_CFAR_edt,		// ocr_edt_ptr func_ptr
			PRMNUM(postCFAR),			// paramc
			3);			// depc
	assert(retval==0);
	RAG_TEMPLATE_REGISTER(post_CFAR_clg);

#ifdef TRACE_LVL_1
ocrPrintf("// create an edt for post_CFAR\n");RAG_FLUSH;
#endif
#ifdef TRACE_LVL_1
#ifdef TG_ARCH
ocrPrintf("// main pOutFile = %lx\n",file_args_lcl.pOutFile);RAG_FLUSH;
#else
ocrPrintf("// main out_detects = %s\n",file_args_lcl.out_detects);RAG_FLUSH;
#endif
#endif
	ocrGuid_t post_CFAR_scg, post_CFAR_evg;
	postCFARPRM_t postCFARParamv;
#ifdef TG_ARCH
	postCFARParamv.pOutFile = file_args_lcl.pOutFile;
#else
	/* Path by value: post_CFAR_edt opens the detects file on its own node. */
	memcpy(postCFARParamv.out_detects, file_args_lcl.out_detects,
	       sizeof(postCFARParamv.out_detects));
#endif
	postCFARParamv.write_detects = file_args_lcl.write_detects;
	retval = ocrEdtCreate(
			&post_CFAR_scg,		// *created_edt_guid
			 post_CFAR_clg,		// edt_template_guid
			EDT_PARAM_DEF,		// paramc
			(uint64_t *)&postCFARParamv,	// *paramv
			EDT_PARAM_DEF,		// depc
			NULL,			// *depv
			EDT_PROP_FINISH,	// properties
			NULL_HINT,		// affinity
			&post_CFAR_evg);	// *outputEvent
	assert(retval==0);

#ifdef TRACE_LVL_1
ocrPrintf("// create a template for CFAR_edt function\n");RAG_FLUSH;
#endif
	ocrGuid_t CFAR_clg;
	extern ocrGuid_t CFAR_edt(uint32_t paramc, uint64_t *paramv, uint32_t depc, ocrEdtDep_t *depv);
	retval = ocrEdtTemplateCreate(
			&CFAR_clg,		// ocrGuid_t *new_guid
			 CFAR_edt,		// ocr_edt_ptr func_ptr
			PRMNUM(CFAR),			// paramc
			5);			// depc
	assert(retval==0);
	RAG_TEMPLATE_REGISTER(CFAR_clg);

#ifdef TRACE_LVL_1
ocrPrintf("// create an edt for CFAR_edt\n");RAG_FLUSH;
#endif
	ocrGuid_t CFAR_scg, CFAR_evg;
    CFARPRM_t CFARParamv;
    CFARParamv.post_CFAR_scg = post_CFAR_scg;
{
	retval = ocrEdtCreate(
			&CFAR_scg,		// *created_edt_guid
			 CFAR_clg,		// edt_template_guid
			EDT_PARAM_DEF,		// paramc
			(u64 *)&CFARParamv,			// *paramv
			EDT_PARAM_DEF,		// depc
			NULL,			// *depv
			EDT_PROP_FINISH,	// properties
			NULL_HINT,		// affinity
			&CFAR_evg);		// *outputEvent
}
	assert(retval==0);

#ifdef TRACE_LVL_1
ocrPrintf("// create an edt for curImage/refImage CDD_edt\n");RAG_FLUSH;
#endif
	ocrGuid_t CCD_scg, CCD_evg;
	retval = ocrEdtCreate(
			&CCD_scg,		// *created_edt_guid
			 CCD_clg,		// edt_template_guid
			EDT_PARAM_DEF,		// paramc
			NULL,			// *paramv
			EDT_PARAM_DEF,		// depc
			NULL,			// *depv
			EDT_PROP_FINISH,	// properties
			NULL_HINT,		// affinity
			&CCD_evg);		// *outputEven
	assert(retval==0);

#ifdef TRACE_LVL_1
ocrPrintf("// create an edt for post_Affine\n");RAG_FLUSH;
#endif
	ocrGuid_t post_Affine_scg, post_Affine_evg;
	retval = ocrEdtCreate(
			&post_Affine_scg,	// *created_edt_guid
			 post_Affine_clg,	// edt_template_guid
			EDT_PARAM_DEF,		// paramc
			NULL,			// *paramv
			EDT_PARAM_DEF,		// depc
			NULL,			// *depv
			EDT_PROP_FINISH,	// properties
			NULL_HINT,		// affinity
			&post_Affine_evg);	// *outputEvent
	assert(retval==0);

#ifdef TRACE_LVL_1
ocrPrintf("// create an edt for post_affine_async_2_edt\n");RAG_FLUSH;
#endif
	ocrGuid_t post_affine_async_2_scg, post_affine_async_2_evg;
	retval = ocrEdtCreate(
			&post_affine_async_2_scg,	// *created_edt_guid
			 post_affine_async_2_clg, 	// edt_template_guid
			EDT_PARAM_DEF,			// paramc
			NULL,				// *paramv
			EDT_PARAM_DEF,			// depc
			NULL,				// *depv
			EDT_PROP_FINISH,		// properties
			NULL_HINT,			// affinity
			&post_affine_async_2_evg);	// *outputEvent
	assert(retval==0);

#ifdef TRACE_LVL_1
ocrPrintf("// create an edt post_affine_async_1_edt\n");RAG_FLUSH;
#endif
	ocrGuid_t post_affine_async_1_scg, post_affine_async_1_evg;
    postAffineAsyncPRM_t postAffineAsyncParamv;
    postAffineAsyncParamv.post_affine_async_scg = post_affine_async_2_scg;
{
	retval = ocrEdtCreate(
			&post_affine_async_1_scg,	// *created_edt_guid
			 post_affine_async_1_clg, 	// edt_template_guid
			EDT_PARAM_DEF,			// paramc
			(u64 *)&postAffineAsyncParamv,				// *paramv
			EDT_PARAM_DEF,			// depc
			NULL,				// *depv
			EDT_PROP_FINISH,		// properties
			NULL_HINT,			// affinity
			&post_affine_async_1_evg);	// *outputEvent
}
	assert(retval==0);

#ifdef TRACE_LVL_1
ocrPrintf("// create an edt for curImage/refImage Affine_edt\n");RAG_FLUSH;
#endif
	ocrGuid_t Affine_scg, Affine_evg;
    affinePRM_t affineParamv;
    affineParamv.post_Affine_scg = post_Affine_scg;
    affineParamv.post_affine_async_scg = post_affine_async_1_scg;

{
	retval = ocrEdtCreate(
			&Affine_scg,		// *created_edt_guid
			 Affine_clg,		// edt_template_guid
			EDT_PARAM_DEF,		// paramc
			(u64 *)&affineParamv,			// *paramv
			EDT_PARAM_DEF,		// depc
			NULL,			// *depv
			EDT_PROP_FINISH,	// properties
			NULL_HINT,		// affinity
			&Affine_evg);		// *outputEvent
}
	assert(retval==0);

#ifdef TRACE_LVL_1
ocrPrintf("// create an edt for curImage FormImage_edt\n");RAG_FLUSH;
#endif
	ocrGuid_t FormImage_scg;
    formImagePRM_t formImageParamv;
    formImageParamv.arg_scg = Affine_scg;
{
	retval = ocrEdtCreate(
			&FormImage_scg,		// *created_edt_guid
			 FormImage_clg,		// edt_template_guid
			EDT_PARAM_DEF,		// paramc
			(u64 *)&formImageParamv,			// *paramv
			EDT_PARAM_DEF,		// depc
			NULL,			// *depv
			EDT_PROP_NONE,		// properties
			NULL_HINT,		// affinity
			NULL);			// *outputEvent
}
	assert(retval==0);

#ifdef TRACE_LVL_1
ocrPrintf("// create an edt for curImage ReadData_edt\n");RAG_FLUSH;
#endif
	ocrGuid_t ReadData_scg;
    readDataPRM_t readDataParamv;
    readDataParamv.arg_scg = FormImage_scg;
{
	retval = ocrEdtCreate(
			&ReadData_scg,		// *created_edt_guid
			 ReadData_clg,		// edt_template_guid
			EDT_PARAM_DEF,		// paramc
			(u64 *)&readDataParamv,			// *paramv
			EDT_PARAM_DEF,		// depc
			NULL,			// *depv
			EDT_PROP_NONE,		// properties
			NULL_HINT,		// affinity
			NULL);			// *outputEvent
}
	assert(retval==0);

#ifdef TRACE_LVL_1
ocrPrintf("// create an edt for refImage FormImage_edt\n");RAG_FLUSH;
#endif
	ocrGuid_t refFormImage_scg;
    formImagePRM_t refFormImageParamv;
    refFormImageParamv.arg_scg = ReadData_scg;
{
	retval = ocrEdtCreate(
			&refFormImage_scg,	// *created_edt_guid
			    FormImage_clg,	// edt_template_guid
			EDT_PARAM_DEF,		// paramc
			(u64 *)&refFormImageParamv,			// *paramv
			EDT_PARAM_DEF,		// depc
			NULL,			// *depv
			EDT_PROP_NONE,		// properties
			NULL_HINT,		// affinity
			NULL);			// *outputEvent
}
	assert(retval==0);

#ifdef TRACE_LVL_1
ocrPrintf("// create an edt for refImage ReadData_edt\n");RAG_FLUSH;
#endif
	ocrGuid_t refReadData_scg;
    readDataPRM_t refReadDataParamv;
    refReadDataParamv.arg_scg = refFormImage_scg;
{
	retval = ocrEdtCreate(
			&refReadData_scg,	// *created_edt_guid
			    ReadData_clg,	// edt_template_guid
			EDT_PARAM_DEF,		// paramc
			(u64 *)&refReadDataParamv,			// *paramv
			EDT_PARAM_DEF,		// depc
			NULL,			// *depv
			EDT_PROP_NONE,		// properties
			NULL_HINT,		// affinity
			NULL);			// *outputEvent
}
	assert(retval==0);

#ifdef TRACE_LVL_1
ocrPrintf("// Read first set of input data\n");RAG_FLUSH;
#endif
RAG_DEF_MACRO_SPAD(refReadData_scg,NULL,NULL,NULL,NULL,image_params_dbg,0);
RAG_DEF_MACRO_SPAD_RO(refReadData_scg,NULL,NULL,NULL,NULL,file_args_dbg,1);
RAG_DEF_MACRO_BSM( refReadData_scg,NULL,NULL,NULL,NULL,X_dbg,2);
RAG_DEF_MACRO_BSM( refReadData_scg,NULL,NULL,NULL,NULL,Pt_dbg,3);
RAG_DEF_MACRO_BSM( refReadData_scg,NULL,NULL,NULL,NULL,Tp_dbg,4);
//	ReadData(image_params, pInFile, pInFile2, pInFile3, X, Pt, Tp);
#ifdef TRACE_LVL_1
ocrPrintf("// Form first image\n");RAG_FLUSH;
#endif
RAG_DEF_MACRO_SPAD_RO(refFormImage_scg,NULL,NULL,NULL,NULL,image_params_dbg,0);
RAG_DEF_MACRO_SPAD_RO(refFormImage_scg,NULL,NULL,NULL,NULL,radar_params_dbg,1);
RAG_DEF_MACRO_BSM (refFormImage_scg,NULL,NULL,NULL,NULL,curImage_dbg,2);
#ifdef RAG_TG_ARCH_NULL_GUID_WORKAROUND
RAG_DEF_MACRO_BSM (refFormImage_scg,NULL,NULL,NULL,NULL,curImage_dbg,3);
#else
RAG_DEF_MACRO_BSM (refFormImage_scg,NULL,NULL,NULL,NULL,NULL_GUID,3);
#endif
//RAG_DEF_MACRO_BSM( refFormImage_scg,NULL,NULL,NULL,NULL,X_dbg,4);
// done by refReadInputs_edt
//RAG_DEF_MACRO_BSM( refFormImage_scg,NULL,NULL,NULL,NULL,Pt_dbg,5);
// done by refReadInputs_edt
//RAG_DEF_MACRO_BSM( refFormImage_scg,NULL,NULL,NULL,NULL,Tp_dbg,6);
// done by refReadInputs_edt
#ifdef RAG_DIG_SPOT
RAG_DEF_MACRO_SPAD(refFormImage_scg,NULL,NULL,NULL,NULL,dig_spot_dbg,7);
#endif
#ifdef RAG_DIG_SPOT
//	FormImage(image_params_dbg,radar_params_dbg,
//		curImage_dbg,X,Pt,Tp,NULL_GUID,dig_spot_dgb);
#else
//	FormImage(image_params_dbg,radar_params_dbg,
//		curImage_dbg,X,Pt,Tp,NULL_GUID);
#endif
	// The DAG below forms exactly one reference and one current image, so
	// NumberImages is not a free parameter: any other value would report a
	// scalar for a problem the program did not run.
	if( image_params->numImages != 2 ) {
		ocrPrintf("NumberImages must be 2. %d Exiting.\n",image_params->numImages);RAG_FLUSH;
		xe_exit(1);
	}
	for(int image=1;image<image_params->numImages;image++) {
#ifdef TRACE_LVL_1
ocrPrintf("// Read second set of input data\n");RAG_FLUSH;
#endif
RAG_DEF_MACRO_SPAD(ReadData_scg,struct ImageParams *,NULL,NULL,NULL,image_params_dbg,0);
RAG_DEF_MACRO_SPAD_RO(ReadData_scg,struct file_args_t,NULL,NULL,NULL,file_args_dbg,1);
//RAG_DEF_MACRO_BSM( ReadData_scg,struct Complex **,NULL,NULL,NULL,X_dbg,2);
//comming from refFormImage
//RAG_DEF_MACRO_BSM( ReadData_scg,float **,NULL,NULL,NULL,Pt_dbg,3);
//comming from refFormImage
//RAG_DEF_MACRO_BSM( ReadData_scg,float *,NULL,NULL,NULL,Tp_dbg,4);
//comming from refFormImage
//		ReadData(image_params, pInFile, pInFile2, pInFile3, X, Pt, Tp);

#ifdef TRACE_LVL_1
ocrPrintf("// Form second image (image_id=%d)\n",image);RAG_FLUSH;
#endif
RAG_DEF_MACRO_SPAD_RO(FormImage_scg,NULL,NULL,NULL,NULL,image_params_dbg,0);
RAG_DEF_MACRO_SPAD_RO(FormImage_scg,NULL,NULL,NULL,NULL,radar_params_dbg,1);
RAG_DEF_MACRO_SPAD(FormImage_scg,NULL,NULL,NULL,NULL,curImage_dbg,2);
RAG_DEF_MACRO_SPAD(FormImage_scg,NULL,NULL,NULL,NULL,refImage_dbg,3);
//RAG_DEF_MACRO_BSM( FormImage_scg,NULL,NULL,NULL,NULL,X_dbg,4);
// done by ReadInputs_edt
//RAG_DEF_MACRO_SBSM FormImage_scg,NULL,NULL,NULL,NULL,Pt_dbg,5);
// done by ReadInputs_edt
//RAG_DEF_MACRO_BSM( FormImage_scg,NULL,NULL,NULL,NULL,Tp_dbg,6);
// done by ReadInputs_edt
#ifdef RAG_DIG_SPOT
RAG_DEF_MACRO_SPAD(FormImage_scg,NULL,NULL,NULL,NULL,dig_spot_dbg,7);
#endif
#ifdef RAG_DIG_SPOT
//		FormImage(image_params_dbg,radar_params_dbg,
//			curImage_dbg,refImage_dbg,X_dbg,Pt_dbg,Tp_dbg,dig_spot_dbg);
#else
//		FormImage(image_params_dbg,radar_params_dbg,
//			curImage_dbg,refImage_dbg,X_dbg,Pt_dbg,Tp_dbg);
#endif

#if RAG_AFFINE_ON
#ifdef TRACE_LVL_1
ocrPrintf("// Affine registration\n");RAG_FLUSH;
#endif
//RAG_DEF_MACRO_SPAD(Affine_scg,NULL,NULL,NULL,NULL,curImage_dbg,0);
// done by FormImage_edt
RAG_DEF_MACRO_SPAD_RO(Affine_scg,NULL,NULL,NULL,NULL,refImage_dbg,1);
RAG_DEF_MACRO_SPAD(Affine_scg,NULL,NULL,NULL,NULL,affine_params_dbg,2);
RAG_DEF_MACRO_SPAD_RO(Affine_scg,NULL,NULL,NULL,NULL,image_params_dbg,3);
//		Affine(curImage_dbg,refImage_dbg,affine_params_dbg, image_params_dbg);
#endif

#ifdef TRACE_LVL_1
ocrPrintf("// Coherent Change Detection (Ncor = %d)\n",image_params->Ncor);RAG_FLUSH;
#endif
		// Coherent Change Detection
RAG_DEF_MACRO_SPAD_RO(CCD_scg,NULL,NULL,NULL,NULL,curImage_dbg,0);
RAG_DEF_MACRO_SPAD_RO(CCD_scg,NULL,NULL,NULL,NULL,refImage_dbg,1);
RAG_DEF_MACRO_SPAD_RO(CCD_scg,NULL,NULL,NULL,NULL,corr_map_dbg,2);
RAG_DEF_MACRO_SPAD_RO(CCD_scg,NULL,NULL,NULL,NULL,image_params_dbg,3);
//	        CCD(curImage, refImage, corr_map, image_params);

#ifdef TRACE_LVL_1
ocrPrintf("// Constant False Alarm Rate\n");RAG_FLUSH;
#endif
RAG_DEF_MACRO_SPAD_RO(CFAR_scg,NULL,NULL,NULL,NULL,corr_map_dbg,0);
RAG_DEF_MACRO_SPAD_RO(CFAR_scg,NULL,NULL,NULL,NULL,image_params_dbg,1);
RAG_DEF_MACRO_SPAD_RO(CFAR_scg,NULL,NULL,NULL,NULL,cfar_params_dbg,2);
RAG_DEF_MACRO_SPAD_RO(CFAR_scg,NULL,NULL,NULL,NULL,Y_dbg,3);
//		CFAR(corr_map, image_params, cfar_params, Y);

RAG_DEF_MACRO_SPAD(post_affine_async_1_scg,NULL,NULL,NULL,NULL,Affine_evg,8);
RAG_DEF_MACRO_SPAD(post_affine_async_2_scg,NULL,NULL,NULL,NULL,post_affine_async_1_evg,8);
RAG_DEF_MACRO_SPAD(post_Affine_scg,        NULL,NULL,NULL,NULL,post_affine_async_2_evg,4);
RAG_DEF_MACRO_SPAD(CCD_scg,                NULL,NULL,NULL,NULL,post_Affine_evg,4);
RAG_DEF_MACRO_SPAD(CFAR_scg,               NULL,NULL,NULL,NULL,CCD_evg,4);
RAG_DEF_MACRO_SPAD(post_CFAR_scg,          NULL,NULL,NULL,NULL,CFAR_evg,2);

	} // while
#ifdef TRACE_LVL_1
ocrPrintf("// leave main_body_edt\n");RAG_FLUSH;
#endif
	return NULL_GUID;
}
//////////////////////////////////////////////////////////////////////////
ocrGuid_t post_main_edt(uint32_t paramc, uint64_t *paramv, uint32_t depc, ocrEdtDep_t *depv)
{
	int retval;
	assert(paramc==0);
	assert(depc==15); // 15th is finish edt event
#ifdef TRACE_LVL_1
ocrPrintf("// enter post_main_edt\n");RAG_FLUSH;
#endif
RAG_REF_MACRO_BSM( struct detects *,Y,NULL,NULL,Y_dbg,0);
RAG_REF_MACRO_SPAD(struct ImageParams,image_params,image_params_ptr,image_params_lcl,image_params_dbg,1);
RAG_REF_MACRO_BSM( float *,image_params_yr_ptr,NULL,NULL,image_params_yr_dbg,2);
RAG_REF_MACRO_BSM( float *,image_params_xr_ptr,NULL,NULL,image_params_xr_dbg,3);
RAG_REF_MACRO_SPAD(struct RadarParams,radar_params,radar_params_ptr,radar_params_lcl,radar_params_dbg,4);
RAG_REF_MACRO_SPAD(struct AffineParams,affine_params,affine_params_ptr,affine_params_lcl,affine_params_dbg,5);
RAG_REF_MACRO_SPAD(struct CfarParams,cfar_params,cfar_params_ptr,cfar_params_lcl,cfar_params_dbg,6);
RAG_REF_MACRO_BSM( struct complexData **,curImage,NULL,NULL,curImage_dbg,7);
RAG_REF_MACRO_BSM( struct complexData **,refImage,NULL,NULL,refImage_dbg,8);
RAG_REF_MACRO_BSM( struct point **,corr_map,NULL,NULL,corr_map_dbg,9);
RAG_REF_MACRO_BSM( struct complexData **,X,NULL,NULL,X_dbg,10);
RAG_REF_MACRO_BSM( struct point **,Pt,NULL,NULL,Pt_dbg,11);
RAG_REF_MACRO_BSM( float *,Tp,NULL,NULL,Tp_dbg,12);
RAG_REF_MACRO_SPAD(struct file_args_t,file_args,file_args_ptr,file_args_lcl,file_args_dbg,13);

	/* No handles to close: file-touching tasks open and close their own. */

#ifdef DEBUG_SSCP
#ifdef TRACE_LVL_1
ocrPrintf("// Output Images to .bin files\n");RAG_FLUSH;
#endif
    {
	// Rebuild the row-pointer tables against this node's copies before the
	// curImage/refImage/corr_map dumps below.
	RAG_REMAP_2D(curImage, image_params->Iy, image_params->Ix, struct complexData);
	RAG_REMAP_2D(refImage, image_params->Iy, image_params->Ix, struct complexData);
	RAG_REMAP_2D(corr_map, image_params->Iy-image_params->Ncor+1,
	                       image_params->Ix-image_params->Ncor+1, struct point);
#ifndef TG_ARCH
        FILE *pOutImg = fopen("images_debug.bin", "wb");
        FILE *pOutCorr = fopen("corr_debug.bin", "wb");

        assert(pOutImg != NULL);
        assert(pOutCorr != NULL);
#endif

#ifndef TG_ARCH
        for(int m=0; m<image_params->Iy; m++)
            fwrite(&curImage[m][0], sizeof(struct complexData), image_params->Ix, pOutImg);
        for(int m=0; m<image_params->Iy; m++)
            fwrite(&refImage[m][0], sizeof(struct complexData), image_params->Ix, pOutImg);
        for(int m=0; m<image_params->Iy-image_params->Ncor+1; m++)
            fwrite(&corr_map[m][0], sizeof(struct point), image_params->Ix-image_params->Ncor+1, pOutCorr);
#else
        for(int m=0; m<image_params->Iy; m++) {
            for(int n=0; n<image_params->Ix; n++) {
		ocrPrintf("cur 0x%x 0x%x\n",*(uint32_t *)&curImage[m][n].real, *(uint32_t *)&curImage[m][n].imag);
	    } // for n
	} // for m

        for(int m=0; m<image_params->Iy; m++) {
            for(int n=0; n<image_params->Ix; n++) {
		ocrPrintf("ref 0x%x 0x%x\n",*(uint32_t *)&refImage[m][n].real, *(uint32_t *)&refImage[m][n].imag);
	    } // for n
	} // for m

        for(int m=0; m<image_params->Iy-image_params->Ncor+1; m++) {
            for(int n=0; n<image_params->Ix-image_params->Ncor+1; n++) {
		ocrPrintf("corr 0x%x 0x%x 0x%x\n",*(uint32_t *)&corr_map[m][n].x, *(uint32_t *)&corr_map[m][n].y,*(uint32_t *)&corr_map[m][n].p);
	    } // for n
	} // for m
#endif

#ifndef TG_ARCH
        fclose(pOutImg);
        fclose(pOutCorr);
#endif
    }
#endif // DEBUG_SSCP

	bsm_free(Y,Y_dbg);

#ifdef RAG_DRAM
	dram_free(corr_map,corr_map_dbg); // corr_map[][]
#else
	 bsm_free(corr_map,corr_map_dbg); // corr_map[][]
#endif

#ifdef RAG_DRAM
	dram_free(refImage,refImage_dbg); //refImage[][]
#else
	 bsm_free(refImage,refImage_dbg); //refImage[][]
#endif

#ifdef RAG_DRAM
	dram_free(curImage,curImage_dbg); // curImage[][]
#else
	 bsm_free(curImage,curImage_dbg); // curImage[][]
#endif

#ifdef RAG_DRAM
	dram_free(Tp,Tp_dbg);  // Tp[]
#else
	 bsm_free(Tp,Tp_dbg);  // Tp[]
#endif

#ifdef RAG_DRAM
	dram_free(Pt,Pt_dbg); // Pt[][]
#else
	 bsm_free(Pt,Pt_dbg); // Pt[][]
#endif

#ifdef RAG_DRAM
        dram_free(X,X_dbg); // X[][]
#else
         bsm_free(X,X_dbg); // X[][]
#endif

        bsm_free(image_params_yr_ptr,image_params_yr_dbg);
        bsm_free(image_params_xr_ptr,image_params_xr_dbg);

	bsm_free(affine_params_ptr,affine_params_dbg);
	bsm_free(image_params_ptr ,image_params_dbg);
	bsm_free(radar_params_ptr ,radar_params_dbg);
	bsm_free(cfar_params_ptr  ,cfar_params_dbg);

	bsm_free(file_args_ptr,file_args_dbg);

#ifdef RAG_DIG_SPOT
        bsm_free(dig_spot_ptr,dig_spot_dbg);
#endif

	for(int i=0;i<templateIndex;i++) {
		retval = ocrEdtTemplateDestroy((ocrGuid_t)templateList[i]);
		assert(retval==0);
	}

#ifdef TRACE_LVL_1
ocrPrintf("// leave post_main_edt\n");RAG_FLUSH;
#endif
	xe_exit(0);
	return NULL_GUID;
}
