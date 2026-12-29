import { randomId } from '../random-id';
export const sessionId: string = randomId().replace(/-/g, '');
