import {handle} from '../upload.mjs';
import config from '../../site/config.js';

export default {fetch: request => handle(request, process.env, config)};
